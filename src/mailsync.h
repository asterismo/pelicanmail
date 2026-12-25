/* mailsync.h - sincronización IMAP en segundo plano y caché local
 *
 * Cada cuenta tiene un hilo propio con su conexión IMAP. La interfaz le
 * encarga trabajos (sincronizar carpetas, bajar un mensaje, marcar leído)
 * y recibe eventos en el hilo principal.
 *
 * Caché en ~/.local/share/pelicanmail/<cuenta>/<carpeta>/ con formato
 * Maildir (cur/new/tmp): los mensajes completos se pueden leer con
 * cualquier programa. Los que solo tienen encabezados van aparte, en
 * .encabezados/, y el estado (UIDVALIDITY, marcas) en .estado.
 *
 * Política por defecto: encabezados de todo y mensaje completo de los
 * últimos 30 días; los más viejos se bajan al abrirlos.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_MAILSYNC_H
#define PELICANMAIL_MAILSYNC_H

#include <glib.h>
#include "account.h"

typedef enum {
    SYNC_EV_FOLDERS,        /* cambió la lista de carpetas */
    SYNC_EV_FOLDER,         /* cambiaron los mensajes de 'folder' */
    SYNC_EV_BODY,           /* llegó el mensaje 'uid' completo: 'path' */
    SYNC_EV_STATUS,         /* texto de progreso; uid: avance en milésimos
                               (0 si no se sabe) */
    SYNC_EV_CONNECTED,      /* conectado y autenticado */
    SYNC_EV_ERROR,          /* error general: 'text' */
    SYNC_EV_AUTH_ERROR,     /* usuario/contraseña rechazados */
    SYNC_EV_CERT_ERROR,     /* certificado no confiable: cert_fpr, cert_info */
    SYNC_EV_SECURITY,       /* la seguridad correcta del puerto es otra: uid =
                               AccountSecurity que funcionó */
    SYNC_EV_SEARCH,         /* resultado de buscar en el contenido: path =
                               UIDs "3,5,9", text = lo buscado */
    SYNC_EV_REPLY,          /* respuesta encontrada en Enviados: path = el
                               archivo (NULL si no está), text = Message-ID */
    SYNC_EV_DONE,           /* terminó un mailsync_check: uid = 1 si salió
                               bien, text = el error si no */
    SYNC_EV_PROGRESS,       /* sincronizando una carpeta: folder, uid = hechos,
                               total, text = la etapa ("encabezados",
                               "mensajes", "datos") */
    SYNC_EV_FOLDER_FAILED,  /* no se pudo crear/borrar/renombrar/vaciar:
                               folder = la carpeta, path = "crear",
                               "borrar", "renombrar" o "vaciar", text = la
                               respuesta del servidor */
    SYNC_EV_MOVE_FAILED     /* el servidor no movió/borró: folder = origen,
                               path = destino (NULL al borrar), uidset,
                               text = la respuesta; uid = cuota usada en
                               milésimos (0 si no se sabe) */
} SyncEventType;

typedef struct {
    SyncEventType type;
    char         *account;   /* id de la cuenta */
    char         *folder;    /* nombre crudo en el servidor */
    guint32       uid;
    char         *path;
    char         *text;
    char         *cert_fpr;
    char         *cert_info;
    char         *uidset;    /* SYNC_EV_MOVE_FAILED */
    guint         total;     /* SYNC_EV_PROGRESS */
} SyncEvent;

typedef void (*SyncEventFunc)(const SyncEvent *ev, gpointer data);

void      mailsync_init(SyncEventFunc func, gpointer data);
void      mailsync_shutdown(void);

/* Arranca (o actualiza) el hilo de la cuenta con sus datos actuales.
 * 'password' puede ser distinta de la guardada (pedida al usuario). */
void      mailsync_start(const Account *a, const char *password);
void      mailsync_stop(const char *account_id);
gboolean  mailsync_running(const char *account_id);

void      mailsync_sync_folders(const char *account_id);
void      mailsync_sync_folder(const char *account_id, const char *folder);
/* Igual, pero al terminar (bien o mal) avisa con SYNC_EV_DONE */
void      mailsync_check(const char *account_id, const char *folder);
/* Guarda una copia en Enviados/Borradores (special = "\\Sent", "\\Drafts");
 * si el servidor no tiene esa carpeta, la crea */
void      mailsync_append_special(const char *account_id, const char *special,
                                  const char *flags, GBytes *data);
/* Carpetas en el servidor (nombres crudos, ya en UTF-7 modificado). Al
 * terminar se relee la lista (SYNC_EV_FOLDERS); si el servidor se niega,
 * SYNC_EV_FOLDER_FAILED. Borrar y vaciar no tienen vuelta atrás. */
void      mailsync_create_folder(const char *account_id, const char *raw);
void      mailsync_delete_folder(const char *account_id, const char *raw);
void      mailsync_rename_folder(const char *account_id, const char *from, const char *to);
void      mailsync_empty_folder(const char *account_id, const char *raw);
/* Pasa todos los mensajes de 'from' a 'to' y borra 'from' */
void      mailsync_merge_folder(const char *account_id, const char *from, const char *to);
void      mailsync_fetch_body(const char *account_id, const char *folder, guint32 uid);
void      mailsync_set_seen(const char *account_id, const char *folder, guint32 uid,
                            gboolean seen);

/* letter: 'F' importante, 'S' leído. uidset: "3,5,9" */
void      mailsync_set_flag(const char *account_id, const char *folder, const char *uidset,
                            char letter, gboolean on);
/* dest NULL: borrar para siempre */
void      mailsync_move(const char *account_id, const char *folder, const char *uidset,
                        const char *dest);
void      mailsync_append(const char *account_id, const char *folder, const char *flags,
                          GBytes *data);
/* Buscar texto en el cuerpo de los mensajes de una carpeta (en el
 * servidor); el resultado llega como SYNC_EV_SEARCH */
void      mailsync_search(const char *account_id, const char *folder, const char *text);
/* Copiar dentro de la misma cuenta (UID COPY) */
void      mailsync_copy(const char *account_id, const char *folder, const char *uidset,
                        const char *dest);
/* Copiar o mover a otra cuenta (dest_acc, dest = carpeta) o a una carpeta
 * local (dest_acc NULL, dest = ruta): se bajan los mensajes completos. Al
 * mover, el original se borra recién cuando el destino lo guardó. */
void      mailsync_transfer(const char *account_id, const char *folder, const char *uidset,
                            const char *dest_acc, const char *dest, gboolean move);
/* Igual, y si el servidor lo guardó, borra el archivo local (mover) */
void      mailsync_append_move(const char *account_id, const char *folder, const char *flags,
                               GBytes *data, const char *local_path);
/* Borra de 'folder' los mensajes con ese encabezado y valor */
void      mailsync_delete_by_header(const char *account_id, const char *folder,
                                    const char *header, const char *value);
/* Nombre en el servidor de Enviados/Papelera/Borradores ("\\Sent"...) o NULL */
char     *mailsync_special_folder(const char *account_id, const char *special);

/* ---------- lectura de la caché (hilo principal) ---------- */

typedef struct {
    char     *name;       /* para mostrar, UTF-8 (último tramo) */
    char     *raw;        /* nombre completo en el servidor */
    char     *parent;     /* raw del padre o NULL */
    char     *special;    /* \Sent, \Trash... o NULL */
    gboolean  noselect;
    guint     unread;
    char      delim;      /* separador de jerarquía del servidor */
} SyncFolder;

typedef struct {
    char     *path;       /* archivo a leer (completo o solo encabezados) */
    guint32   uid;
    gboolean  full;       /* TRUE: mensaje completo en caché */
    gboolean  seen;
    gboolean  flagged;    /* importante (\\Flagged) */
    gboolean  answered;   /* respondido (\\Answered) */
} SyncEntry;

GPtrArray *mailsync_cached_folders(const char *account_id);       /* SyncFolder* */
char      *mailsync_folder_sort_key(const char *name);
/* Busca en 'sent' la respuesta a 'msgid' (In-Reply-To o References), la
 * baja y avisa con SYNC_EV_REPLY */
void       mailsync_find_reply(const char *account_id, const char *sent, const char *msgid);
GPtrArray *mailsync_cached_entries(const char *account_id, const char *folder); /* SyncEntry* */
char      *mailsync_cache_dir(const char *account_id, const char *folder);

#endif
