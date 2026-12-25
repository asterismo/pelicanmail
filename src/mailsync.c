/* mailsync.c - sincronización IMAP en segundo plano y caché local
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <stdlib.h>
#include <string.h>
#include <glib/gstdio.h>
#include "mailsync.h"
#include "imap.h"
#include "localstore.h"
#include "i18n.h"
#include "netlog.h"

#define RECENT_DAYS  30     /* mensajes completos de los últimos N días */
#define IDLE_LOGOUT  300    /* segundos sin trabajo antes de desconectar */

/* ====================================================================
 * Eventos hacia el hilo principal
 * ==================================================================== */

static SyncEventFunc handler;
static gpointer      handler_data;

static void
event_free(SyncEvent *ev)
{
    g_free(ev->account);
    g_free(ev->folder);
    g_free(ev->path);
    g_free(ev->text);
    g_free(ev->cert_fpr);
    g_free(ev->cert_info);
    g_free(ev->uidset);
    g_free(ev);
}

static gboolean
dispatch(gpointer data)
{
    SyncEvent *ev = data;
    if (handler)
        handler(ev, handler_data);
    event_free(ev);
    return FALSE;
}

static void
emit(SyncEventType type, const char *acc, const char *folder, guint32 uid,
     const char *path, const char *text)
{
    SyncEvent *ev = g_new0(SyncEvent, 1);
    ev->type = type;
    ev->account = g_strdup(acc);
    ev->folder = g_strdup(folder);
    ev->uid = uid;
    ev->path = g_strdup(path);
    ev->text = g_strdup(text);
    g_idle_add(dispatch, ev);
}

static void
emit_status(const char *acc, const char *fmt, ...)
{
    va_list ap;
    char   *t;
    va_start(ap, fmt);
    t = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    emit(SYNC_EV_STATUS, acc, NULL, 0, NULL, t);
    g_free(t);
}


/* ====================================================================
 * Caché en disco
 * ==================================================================== */

static char *
account_dir(const char *acc)
{
    return g_build_filename(g_get_user_data_dir(), "pelicanmail", acc, NULL);
}

char *
mailsync_cache_dir(const char *acc, const char *folder)
{
    char *esc = g_uri_escape_string(folder, NULL, FALSE);   /* «/» → %2F */
    char *ad = account_dir(acc);
    char *d = g_build_filename(ad, esc, NULL);
    g_free(esc);
    g_free(ad);
    return d;
}

static void
ensure_maildir(const char *dir)
{
    const char *sub[] = { "cur", "new", "tmp", ".encabezados" };
    guint       i;
    for (i = 0; i < G_N_ELEMENTS(sub); i++) {
        char *d = g_build_filename(dir, sub[i], NULL);
        g_mkdir_with_parents(d, 0700);
        g_free(d);
    }
}

/* Escribe en tmp/ y renombra: un lector nunca ve un archivo a medias */
static char *
write_atomic(const char *dir, const char *subdir, const char *name, GBytes *data)
{
    char  *tmp = g_build_filename(dir, "tmp", name, NULL);
    char  *dst = g_build_filename(dir, subdir, name, NULL);
    gsize  len;
    const char *buf = g_bytes_get_data(data, &len);

    if (!g_file_set_contents(tmp, buf, len, NULL) || g_rename(tmp, dst) != 0) {
        g_unlink(tmp);
        g_free(dst);
        dst = NULL;
    }
    g_free(tmp);
    return dst;
}

static guint32
uid_of(const char *fname)
{
    return (guint32) strtoul(fname, NULL, 10);
}

static const char *
flags_of(const char *fname)
{
    const char *p = strstr(fname, ":2,");
    return p ? p + 3 : "";
}

/* uid -> nombre de archivo, de cur/ o de .encabezados/ */
static GHashTable *
scan_dir(const char *dir, const char *sub)
{
    GHashTable *h = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    char       *d = g_build_filename(dir, sub, NULL);
    GDir       *gd = g_dir_open(d, 0, NULL);
    const char *e;

    while (gd && (e = g_dir_read_name(gd))) {
        guint32 uid = uid_of(e);
        if (uid)
            g_hash_table_insert(h, GUINT_TO_POINTER(uid), g_strdup(e));
    }
    if (gd)
        g_dir_close(gd);
    g_free(d);
    return h;
}

static void
clear_dir(const char *dir, const char *sub)
{
    char       *d = g_build_filename(dir, sub, NULL);
    GDir       *gd = g_dir_open(d, 0, NULL);
    const char *e;

    while (gd && (e = g_dir_read_name(gd))) {
        char *f = g_build_filename(d, e, NULL);
        g_unlink(f);
        g_free(f);
    }
    if (gd)
        g_dir_close(gd);
    g_free(d);
}

static GKeyFile *
load_kf(const char *path)
{
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL);
    return kf;
}

static void
save_kf(GKeyFile *kf, const char *path)
{
    char *data = g_key_file_to_data(kf, NULL, NULL);
    char *tmp = g_strconcat(path, ".nuevo", NULL);
    if (g_file_set_contents(tmp, data, -1, NULL))
        g_rename(tmp, path);
    g_free(tmp);
    g_free(data);
}

/* Los nombres de carpeta pueden tener «[», «]» o caracteres de control
 * (p. ej. «[Gmail]/Enviados»), que GKeyFile no acepta como grupo: se
 * guardan escapados con %XX. */
static char *
group_of(const char *raw)
{
    GString    *g = g_string_new(NULL);
    const char *p;
    for (p = raw; *p; p++) {
        if (*p == '[' || *p == ']' || *p == '%' || (guchar) *p < 0x20)
            g_string_append_printf(g, "%%%02X", (guchar) *p);
        else
            g_string_append_c(g, *p);
    }
    return g_string_free(g, FALSE);
}

static char *
raw_of(const char *group)
{
    char *r = g_uri_unescape_string(group, NULL);
    return r ? r : g_strdup(group);
}

static char *
folders_file(const char *acc)
{
    char *ad = account_dir(acc);
    char *f = g_build_filename(ad, "carpetas", NULL);
    g_free(ad);
    return f;
}

static void
set_folder_unread(const char *acc, const char *folder, guint unread)
{
    char     *f = folders_file(acc);
    GKeyFile *kf = load_kf(f);
    char     *g = group_of(folder);
    if (g_key_file_has_group(kf, g)) {
        g_key_file_set_integer(kf, g, "no_leidos", unread);
        save_kf(kf, f);
    }
    g_free(g);
    g_key_file_free(kf);
    g_free(f);
}

/* ====================================================================
 * Hilo por cuenta
 * ==================================================================== */

typedef enum { JOB_FOLDERS, JOB_FOLDER, JOB_BODY, JOB_SEEN, JOB_FLAG, JOB_MOVE,
               JOB_DELETE, JOB_APPEND, JOB_DELETE_HDR, JOB_COPY, JOB_TRANSFER,
               JOB_SEARCH, JOB_FIND_REPLY, JOB_MKDIR, JOB_RMDIR, JOB_RENAME,
               JOB_EMPTY, JOB_APPEND_SPECIAL, JOB_LOCAL_COPIES, JOB_MERGE, JOB_NOP,
               JOB_QUIT } JobType;

typedef struct {
    JobType  type;
    char    *folder;
    guint32  uid;
    gboolean seen;       /* SEEN/FLAG: activar o quitar */
    char     letter;     /* FLAG: letra Maildir (F, S...) */
    char    *uidset;     /* FLAG/MOVE/DELETE: "3,5,9" */
    char    *dest;       /* MOVE: carpeta destino */
    char    *flags;      /* APPEND: "\\Seen" */
    char    *delete_after; /* APPEND: archivo local a borrar si salió bien */
    /* APPEND: mensaje IMAP de otra cuenta a borrar si salió bien (mover) */
    char    *after_acc, *after_folder;
    guint32  after_uid;
    /* TRANSFER: destino en otra cuenta (dest_acc + dest) o carpeta local
     * (dest_acc NULL, dest = ruta); seen = TRUE para mover */
    char    *dest_acc;
    GBytes  *data;       /* APPEND: mensaje */
    gboolean report;     /* FOLDER: avisar con SYNC_EV_DONE al terminar */
} Job;

typedef struct {
    char           *id;
    GThread        *thread;
    GAsyncQueue    *queue;
    GMutex          lock;          /* protege los datos de conexión */
    char           *host, *user, *pass, *tls_fpr;
    char           *label;         /* nombre de la cuenta para el registro */
    char           *email;         /* dirección de la cuenta */
    GAsyncQueue    *urgent;        /* mensajes que el usuario abrió: van antes */
    gboolean        local_checked; /* ya se buscaron copias locales varadas */
    int             port;
    AccountSecurity sec;
    /* solo los usa el hilo */
    ImapConn       *conn;
    char           *selected;
    gboolean        failed;        /* error de credenciales/certificado */
} Worker;

static gboolean dispatch(gpointer data);
/* Avance de la sincronización de una carpeta (para la barra de abajo) */
static void
emit_progress(Worker *w, const char *folder, guint done, guint total, const char *phase)
{
    SyncEvent *ev = g_new0(SyncEvent, 1);
    ev->type = SYNC_EV_PROGRESS;
    ev->account = g_strdup(w->id);
    ev->folder = g_strdup(folder);
    ev->uid = done;
    ev->total = total;
    ev->text = g_strdup(phase);
    g_idle_add(dispatch, ev);
}

static GHashTable *workers;   /* id -> Worker* (hilo principal) */

static void
job_free(Job *j)
{
    g_free(j->folder);
    g_free(j->uidset);
    g_free(j->dest);
    g_free(j->flags);
    g_free(j->delete_after);
    g_free(j->after_acc);
    g_free(j->after_folder);
    g_free(j->dest_acc);
    if (j->data)
        g_bytes_unref(j->data);
    g_free(j);
}

static void
push_job(const char *acc, Job *j)
{
    Worker *w = workers ? g_hash_table_lookup(workers, acc) : NULL;
    if (!w) {
        job_free(j);
        return;
    }
    g_async_queue_push(w->queue, j);
}

static void
push(const char *acc, JobType type, const char *folder, guint32 uid, gboolean seen)
{
    Worker *w = workers ? g_hash_table_lookup(workers, acc) : NULL;
    Job    *j;

    if (!w)
        return;
    j = g_new0(Job, 1);
    j->type = type;
    j->folder = g_strdup(folder);
    j->uid = uid;
    j->seen = seen;
    g_async_queue_push(w->queue, j);
}

static void
disconnect(Worker *w)
{
    if (w->conn)
        imap_logout(w->conn);
    w->conn = NULL;
    g_free(w->selected);
    w->selected = NULL;
}

static gboolean
ensure_conn(Worker *w)
{
    char    *host, *user, *pass, *fpr, *cert_fpr = NULL, *cert_info = NULL;
    int      port;
    AccountSecurity sec;
    GError  *err = NULL;

    if (w->conn)
        return TRUE;
    if (w->failed)
        return FALSE;   /* espera a que la interfaz actualice los datos */

    g_mutex_lock(&w->lock);
    host = g_strdup(w->host); user = g_strdup(w->user);
    pass = g_strdup(w->pass); fpr = g_strdup(w->tls_fpr);
    port = w->port; sec = w->sec;
    g_mutex_unlock(&w->lock);

    emit_status(w->id, _("Connecting to %s…"), host);
    {
        AccountSecurity used = sec;
        w->conn = imap_connect(host, port, sec, fpr, NULL, &cert_fpr, &cert_info, &used, &err);
        if (w->conn && used != sec) {
            /* el puerto era de STARTTLS: recordarlo para la próxima */
            g_mutex_lock(&w->lock);
            w->sec = used;
            g_mutex_unlock(&w->lock);
            emit(SYNC_EV_SECURITY, w->id, NULL, used, NULL, NULL);
        }
    }
    if (w->conn && !imap_login(w->conn, user, pass ? pass : "", &err)) {
        imap_logout(w->conn);
        w->conn = NULL;
    }
    if (!w->conn) {
        SyncEvent *ev = g_new0(SyncEvent, 1);
        netlog(NETLOG_ERROR, "IMAP", "%s", err ? err->message : _("Unknown error"));
        ev->account = g_strdup(w->id);
        ev->text = g_strdup(err ? err->message : _("Unknown error"));
        if (err && err->domain == IMAP_ERROR && err->code == IMAP_ERROR_CERT) {
            ev->type = SYNC_EV_CERT_ERROR;
            ev->cert_fpr = cert_fpr; cert_fpr = NULL;
            ev->cert_info = cert_info; cert_info = NULL;
            w->failed = TRUE;
        } else if (err && err->domain == IMAP_ERROR && err->code == IMAP_ERROR_AUTH) {
            ev->type = SYNC_EV_AUTH_ERROR;
            w->failed = TRUE;
        } else {
            ev->type = SYNC_EV_ERROR;
        }
        g_idle_add(dispatch, ev);
    } else {
        emit(SYNC_EV_CONNECTED, w->id, NULL, 0, NULL, host);
    }
    g_clear_error(&err);
    g_free(cert_fpr); g_free(cert_info);
    if (pass) memset(pass, 0, strlen(pass));
    g_free(host); g_free(user); g_free(pass); g_free(fpr);
    return w->conn != NULL;
}

static gboolean
select_folder(Worker *w, const char *folder, ImapSelect *sel, GError **err)
{
    ImapSelect tmp;
    if (!sel)
        sel = &tmp;
    if (!imap_select(w->conn, folder, FALSE, sel, err))
        return FALSE;
    g_free(w->selected);
    w->selected = g_strdup(folder);
    return TRUE;
}

/* ---------- trabajo: lista de carpetas ---------- */

static gboolean
do_folders(Worker *w, GError **err)
{
    GPtrArray *list = imap_list(w->conn, err);
    char      *f;
    GKeyFile  *old, *kf;
    guint      i;

    if (!list)
        return FALSE;
    f = folders_file(w->id);
    {
        char *ad = account_dir(w->id);
        g_mkdir_with_parents(ad, 0700);
        g_free(ad);
    }
    old = load_kf(f);
    kf = g_key_file_new();
    for (i = 0; i < list->len; i++) {
        ImapFolder *fo = list->pdata[i];
        char        d[2] = { fo->delim, 0 };
        guint       unseen = 0;
        char       *g = group_of(fo->raw);

        g_key_file_set_string(kf, g, "nombre", fo->name);
        g_key_file_set_string(kf, g, "separador", d);
        g_key_file_set_boolean(kf, g, "noselect", fo->noselect);
        if (fo->special)
            g_key_file_set_string(kf, g, "especial", fo->special);
        if (!fo->noselect && imap_status_unseen(w->conn, fo->raw, &unseen, NULL))
            g_key_file_set_integer(kf, g, "no_leidos", unseen);
        else
            g_key_file_set_integer(kf, g, "no_leidos",
                                   g_key_file_get_integer(old, g, "no_leidos", NULL));
        g_free(g);
    }
    save_kf(kf, f);
    g_key_file_free(kf);
    g_key_file_free(old);
    g_free(f);
    emit_status(w->id, ngettext("Folder list up to date (%u folder)",
                                "Folder list up to date (%u folders)", list->len), list->len);
    g_ptr_array_free(list, TRUE);
    emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
    return TRUE;
}

/* ---------- trabajo: sincronizar una carpeta ---------- */

typedef struct {
    Worker     *w;
    const char *folder;
    const char *dir;
    GHashTable *flags;     /* uid -> flags (char*) del servidor */
    GHashTable *hdrs;      /* uid -> archivo en .encabezados */
    guint       done, total;
} FetchCtx;
static void
list_progress(gpointer data, const char *folder, guint done, guint total)
{
    emit_progress(data, folder, done, total, "lista");
}

static gboolean fetch_chunked(Worker *w, const char *folder, GArray *uids, gboolean headers_only,
                              ImapEachFunc cb, FetchCtx *fc, GError **err);

static void
save_full(guint32 uid, GBytes *data, gpointer user)
{
    FetchCtx   *fc = user;
    const char *fl = g_hash_table_lookup(fc->flags, GUINT_TO_POINTER(uid));
    char       *name = g_strdup_printf("%u:2,%s", uid, fl ? fl : "");
    char       *path = write_atomic(fc->dir, "cur", name, data);
    const char *hdr = g_hash_table_lookup(fc->hdrs, GUINT_TO_POINTER(uid));

    if (path && hdr) {   /* ya no hace falta la copia de solo encabezados */
        char *h = g_build_filename(fc->dir, ".encabezados", hdr, NULL);
        g_unlink(h);
        g_free(h);
    }
    g_free(path);
    g_free(name);
    if (++fc->done % 20 == 0 || fc->done == fc->total)
        emit_progress(fc->w, fc->folder, fc->done, fc->total, "mensajes");
    if (fc->done % 20 == 0) {
        char *t = g_strdup_printf(_("Downloading %u of %u…"), fc->done, fc->total);
        /* uid: avance en milésimos, para la barra de «Recibir» */
        emit(SYNC_EV_STATUS, fc->w->id, fc->folder, 500 + fc->done * 500 / fc->total, NULL, t);
        g_free(t);
    }
}

/* Copias de solo encabezados de versiones anteriores: no traían el tamaño
 * ni los adjuntos del mensaje entero (la lista mostraba unos cientos de
 * bytes y sin clip). Se piden al servidor (RFC822.SIZE y BODYSTRUCTURE,
 * que es poco) y se anotan al principio. Una sola vez por carpeta. */
typedef struct {
    const char *dir;
    GHashTable *hdrs;
    guint       done;
} Annotate;

static void
annotate_one(guint32 uid, gint64 size, gint natt, gpointer user)
{
    Annotate   *a = user;
    const char *name = g_hash_table_lookup(a->hdrs, GUINT_TO_POINTER(uid));
    char       *p, *data = NULL;
    gsize       len;

    if (!name || size < 0)
        return;
    p = g_build_filename(a->dir, ".encabezados", name, NULL);
    if (g_file_get_contents(p, &data, &len, NULL) && !g_str_has_prefix(data, "X-PelicanMail-Size:")) {
        GString *g = g_string_sized_new(len + 80);
        GBytes  *b;
        g_string_append_printf(g, "X-PelicanMail-Size: %" G_GINT64_FORMAT "\r\n", size);
        if (natt >= 0)
            g_string_append_printf(g, "X-PelicanMail-Adjuntos: %d\r\n", natt);
        g_string_append_len(g, data, len);
        b = g_string_free_to_bytes(g);
        g_free(write_atomic(a->dir, ".encabezados", name, b));
        g_bytes_unref(b);
        a->done++;
    }
    g_free(data);
    g_free(p);
}

static gboolean service_urgent(Worker *w, const char *resume);

static void
annotate_old_headers(Worker *w, const char *folder, const char *dir, const char *estado,
                     GHashTable *hdrs, GArray *fresh)
{
    GKeyFile      *kf = load_kf(estado);
    GHashTable    *skip = g_hash_table_new(g_direct_hash, g_direct_equal);
    GArray        *uids = g_array_new(FALSE, FALSE, sizeof(guint32));
    GHashTableIter it;
    gpointer       k;
    Annotate       a = { dir, hdrs, 0 };
    guint          i;

    if (g_key_file_get_integer(kf, "estado", "encabezados_v", NULL) >= 2) {
        g_key_file_free(kf);
        g_hash_table_destroy(skip);
        g_array_free(uids, TRUE);
        return;
    }
    for (i = 0; i < fresh->len; i++)   /* recién bajados: ya vienen anotados */
        g_hash_table_add(skip, GUINT_TO_POINTER(g_array_index(fresh, guint32, i)));
    g_hash_table_iter_init(&it, hdrs);
    while (g_hash_table_iter_next(&it, &k, NULL))
        if (!g_hash_table_contains(skip, k)) {
            guint32 u = GPOINTER_TO_UINT(k);
            g_array_append_val(uids, u);
        }
    {
        gboolean ok = TRUE;
        for (i = 0; i < uids->len && ok; i += 500) {
            guint n = MIN(500, uids->len - i);
            ok = imap_fetch_infos_struct(w->conn, (guint32 *) uids->data + i, n, annotate_one,
                                         &a, NULL);
            emit_progress(w, folder, i + n, uids->len, "datos");
            ok = ok && service_urgent(w, folder);
        }
        if (ok) {
            g_key_file_set_integer(kf, "estado", "encabezados_v", 2);
            save_kf(kf, estado);
        }
    }
    g_key_file_free(kf);
    g_hash_table_destroy(skip);
    g_array_free(uids, TRUE);
}

static void
save_hdr(guint32 uid, GBytes *data, gpointer user)
{
    FetchCtx *fc = user;
    char     *name = g_strdup_printf("%u", uid);
    g_free(write_atomic(fc->dir, ".encabezados", name, data));
    g_free(name);
    if (++fc->done % 20 == 0 || fc->done == fc->total)
        emit_progress(fc->w, fc->folder, fc->done, fc->total, "encabezados");
    if (fc->done % 50 == 0) {
        char *t = g_strdup_printf(_("Downloading headers: %u of %u…"), fc->done, fc->total);
        emit(SYNC_EV_STATUS, fc->w->id, fc->folder, fc->done * 500 / fc->total, NULL, t);
        g_free(t);
    }
}

static gboolean do_body(Worker *w, const char *folder, guint32 uid, GError **err);

/* Atiende los mensajes que el usuario abrió mientras tanto. Si se cambió
 * de carpeta, vuelve a 'resume' para seguir con lo que se estaba haciendo. */
static gboolean
service_urgent(Worker *w, const char *resume)
{
    Job     *j;
    gboolean moved = FALSE;

    while ((j = g_async_queue_try_pop(w->urgent))) {
        GError *e = NULL;
        if (!do_body(w, j->folder, j->uid, &e) && e)
            emit(SYNC_EV_ERROR, w->id, j->folder, j->uid, NULL, e->message);
        g_clear_error(&e);
        if (resume && g_strcmp0(j->folder, resume))
            moved = TRUE;
        job_free(j);
    }
    if (moved && w->conn)
        return select_folder(w, resume, NULL, NULL);
    return TRUE;
}

/* imap_fetch_many en tandas, atendiendo entre tanda y tanda lo urgente */
static gboolean
fetch_chunked(Worker *w, const char *folder, GArray *uids, gboolean headers_only,
              ImapEachFunc cb, FetchCtx *fc, GError **err)
{
    guint chunk = headers_only ? 200 : 25, i;

    for (i = 0; i < uids->len; i += chunk) {
        guint n = MIN(chunk, uids->len - i);
        if (!imap_fetch_many(w->conn, (guint32 *) uids->data + i, n, headers_only, cb, fc, err))
            return FALSE;
        if (!service_urgent(w, folder))
            return FALSE;
        /* cada tanto, que la lista se ponga al día (las copias completas
         * reemplazan a las de solo encabezados) */
        if ((i / chunk) % (headers_only ? 10 : 80) == (headers_only ? 9u : 79u))
            emit(SYNC_EV_FOLDER, w->id, folder, 0, NULL, NULL);
    }
    return TRUE;
}

static gboolean
do_folder(Worker *w, const char *folder, GError **err)
{
    ImapSelect  sel;
    char       *dir = mailsync_cache_dir(w->id, folder);
    char       *estado = g_build_filename(dir, ".estado", NULL);
    GKeyFile   *kf;
    GPtrArray  *infos;
    GHashTable *full, *hdrs, *server;
    GArray     *need_full, *need_hdr;
    GHashTableIter it;
    gpointer    k, v;
    gint64      recent = g_get_real_time() / G_USEC_PER_SEC - RECENT_DAYS * 86400;
    guint       i, unread = 0;
    gboolean    ok = FALSE;
    FetchCtx    fc;

    ensure_maildir(dir);
    if (!select_folder(w, folder, &sel, err))
        goto out0;

    kf = load_kf(estado);
    if ((guint32) g_key_file_get_uint64(kf, "estado", "uidvalidity", NULL) != sel.uidvalidity) {
        /* los UID dejaron de valer: se descarta la caché de la carpeta */
        clear_dir(dir, "cur");
        clear_dir(dir, ".encabezados");
        g_key_file_remove_group(kf, "marcas", NULL);
    }

    if (sel.exists > 2000)   /* la lista de una carpeta grande también tarda */
        imap_set_progress(w->conn, list_progress, w, folder, sel.exists);
    infos = sel.exists ? imap_fetch_infos(w->conn, err)
                       : g_ptr_array_new_with_free_func((GDestroyNotify) imap_msginfo_free);
    imap_set_progress(w->conn, NULL, NULL, NULL, 0);
    if (infos && sel.exists > 2000)
        emit_progress(w, folder, sel.exists, sel.exists, "lista");
    if (!infos) {
        g_key_file_free(kf);
        goto out0;
    }

    full = scan_dir(dir, "cur");
    hdrs = scan_dir(dir, ".encabezados");
    server = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    need_full = g_array_new(FALSE, FALSE, sizeof(guint32));
    need_hdr = g_array_new(FALSE, FALSE, sizeof(guint32));
    g_key_file_remove_group(kf, "marcas", NULL);

    for (i = 0; i < infos->len; i++) {
        ImapMsgInfo *m = infos->pdata[i];
        const char  *have = g_hash_table_lookup(full, GUINT_TO_POINTER(m->uid));
        char         key[16];

        g_hash_table_insert(server, GUINT_TO_POINTER(m->uid), g_strdup(m->flags));
        g_snprintf(key, sizeof key, "%u", m->uid);
        g_key_file_set_string(kf, "marcas", key, m->flags);
        if (!strchr(m->flags, 'S'))
            unread++;

        if (have) {
            /* actualizar marcas en el nombre del archivo (Maildir) */
            if (strcmp(flags_of(have), m->flags) != 0) {
                char *nn = g_strdup_printf("%u:2,%s", m->uid, m->flags);
                char *a = g_build_filename(dir, "cur", have, NULL);
                char *b = g_build_filename(dir, "cur", nn, NULL);
                g_rename(a, b);
                g_free(a); g_free(b); g_free(nn);
            }
        } else if (m->internaldate >= recent) {
            g_array_append_val(need_full, m->uid);
        } else if (!g_hash_table_contains(hdrs, GUINT_TO_POINTER(m->uid))) {
            g_array_append_val(need_hdr, m->uid);
        }
    }

    /* muchos mensajes recientes sin bajar (una carpeta nueva): primero sus
     * encabezados, así la lista aparece enseguida y se ve el avance; los
     * mensajes enteros llegan después y reemplazan esas copias */
    if (need_full->len > 100)
        for (i = 0; i < need_full->len; i++) {
            guint32 u = g_array_index(need_full, guint32, i);
            if (!g_hash_table_contains(hdrs, GUINT_TO_POINTER(u)))
                g_array_append_val(need_hdr, u);
        }

    /* borrar de la caché lo que ya no está en el servidor */
    g_hash_table_iter_init(&it, full);
    while (g_hash_table_iter_next(&it, &k, &v))
        if (!g_hash_table_contains(server, k)) {
            char *p = g_build_filename(dir, "cur", (char *) v, NULL);
            g_unlink(p);
            g_free(p);
        }
    g_hash_table_iter_init(&it, hdrs);
    while (g_hash_table_iter_next(&it, &k, &v))
        if (!g_hash_table_contains(server, k)) {
            char *p = g_build_filename(dir, ".encabezados", (char *) v, NULL);
            g_unlink(p);
            g_free(p);
        }

    g_key_file_set_uint64(kf, "estado", "uidvalidity", sel.uidvalidity);
    g_key_file_set_uint64(kf, "estado", "uidnext", sel.uidnext);
    save_kf(kf, estado);
    g_key_file_free(kf);
    set_folder_unread(w->id, folder, unread);

    /* primero los encabezados (rápido), así la lista aparece enseguida */
    fc.w = w; fc.folder = folder; fc.dir = dir; fc.flags = server; fc.hdrs = hdrs;
    ok = TRUE;
    if (need_hdr->len) {
        fc.done = 0; fc.total = need_hdr->len;
        ok = fetch_chunked(w, folder, need_hdr, TRUE, save_hdr, &fc, err);
        emit(SYNC_EV_FOLDER, w->id, folder, 0, NULL, NULL);
    }
    if (ok)
        annotate_old_headers(w, folder, dir, estado, hdrs, need_hdr);
    if (ok && need_full->len) {
        fc.done = 0; fc.total = need_full->len;
        ok = fetch_chunked(w, folder, need_full, FALSE, save_full, &fc, err);
    }
    emit(SYNC_EV_FOLDER, w->id, folder, 0, NULL, NULL);
    emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);   /* contadores */
    if (ok) {
        char *nice = g_ascii_strcasecmp(folder, "INBOX") ? imap_mutf7_to_utf8(folder)
                                                         : g_strdup(_("Inbox"));
        emit_status(w->id, _("%s up to date (%u unread)"), nice, unread);
        g_free(nice);
    }

    g_array_free(need_full, TRUE);
    g_array_free(need_hdr, TRUE);
    g_hash_table_destroy(full);
    g_hash_table_destroy(hdrs);
    g_hash_table_destroy(server);
    g_ptr_array_free(infos, TRUE);
out0:
    g_free(estado);
    g_free(dir);
    return ok;
}

/* ---------- trabajo: bajar un mensaje al abrirlo ---------- */

static gboolean
do_body(Worker *w, const char *folder, guint32 uid, GError **err)
{
    char       *dir = mailsync_cache_dir(w->id, folder);
    char       *estado = g_build_filename(dir, ".estado", NULL);
    GKeyFile   *kf = load_kf(estado);
    char        key[16], *flags, *name, *path, *hdr;
    GBytes     *data;

    g_snprintf(key, sizeof key, "%u", uid);
    flags = g_key_file_get_string(kf, "marcas", key, NULL);
    ensure_maildir(dir);
    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err))
        data = NULL;
    else
        data = imap_fetch_uid(w->conn, uid, FALSE, err);
    if (data) {
        name = g_strdup_printf("%u:2,%s", uid, flags ? flags : "");
        path = write_atomic(dir, "cur", name, data);
        hdr = g_build_filename(dir, ".encabezados", key, NULL);
        g_unlink(hdr);
        emit(SYNC_EV_BODY, w->id, folder, uid, path, NULL);
        g_free(hdr); g_free(path); g_free(name);
        g_bytes_unref(data);
    }
    g_free(flags);
    g_key_file_free(kf);
    g_free(estado);
    g_free(dir);
    return data != NULL;
}

/* ---------- trabajo: marcas (leído, importante) ---------- */

static const char *
imap_flag_name(char letter)
{
    switch (letter) {
    case 'S': return "\\Seen";
    case 'F': return "\\Flagged";
    case 'R': return "\\Answered";
    case 'T': return "\\Deleted";
    case 'D': return "\\Draft";
    }
    return NULL;
}

/* Cambia una letra en las marcas guardadas y en el nombre del archivo */
static void
local_set_flag(const char *dir, GKeyFile *kf, GHashTable *full, guint32 uid,
               char letter, gboolean on)
{
    char        key[16], *old, *nf;
    const char *have, *c;
    GString    *s = g_string_new(NULL);

    g_snprintf(key, sizeof key, "%u", uid);
    old = g_key_file_get_string(kf, "marcas", key, NULL);
    for (c = "DFRST"; *c; c++) {   /* rehacer las marcas en orden */
        gboolean set = (*c == letter) ? on : (old && strchr(old, *c));
        if (set)
            g_string_append_c(s, *c);
    }
    nf = g_string_free(s, FALSE);
    g_key_file_set_string(kf, "marcas", key, nf);
    have = g_hash_table_lookup(full, GUINT_TO_POINTER(uid));
    if (have) {
        char *nn = g_strdup_printf("%u:2,%s", uid, nf);
        char *a = g_build_filename(dir, "cur", have, NULL);
        char *b = g_build_filename(dir, "cur", nn, NULL);
        g_rename(a, b);
        g_free(a); g_free(b); g_free(nn);
    }
    g_free(old);
    g_free(nf);
}

static gboolean
do_flag(Worker *w, const char *folder, const char *uidset, char letter, gboolean on,
        GError **err)
{
    char       *dir = mailsync_cache_dir(w->id, folder);
    char       *estado = g_build_filename(dir, ".estado", NULL);
    gboolean    ok = FALSE;

    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err))
        goto out;
    ok = imap_store_flags(w->conn, uidset, imap_flag_name(letter), on, err);
    if (ok) {
        GKeyFile   *kf = load_kf(estado);
        GHashTable *full = scan_dir(dir, "cur");
        char      **uids = g_strsplit(uidset, ",", -1);
        int         i;
        for (i = 0; uids[i]; i++)
            local_set_flag(dir, kf, full, (guint32) strtoul(uids[i], NULL, 10), letter, on);
        save_kf(kf, estado);
        g_strfreev(uids);
        g_hash_table_destroy(full);
        g_key_file_free(kf);
        if (letter == 'S') {
            guint unseen = 0;
            if (imap_status_unseen(w->conn, folder, &unseen, NULL)) {
                set_folder_unread(w->id, folder, unseen);
                emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
            }
        } else if (letter == 'R') {   /* respondido: que aparezca la flecha */
            emit(SYNC_EV_FOLDER, w->id, folder, 0, NULL, NULL);
        }
    }
out:
    g_free(estado);
    g_free(dir);
    return ok;
}

/* ---------- trabajo: mover y borrar ---------- */

/* Saca de la caché local los mensajes que ya no están en la carpeta */
static void
local_forget(const char *dir, const char *uidset)
{
    char       *estado = g_build_filename(dir, ".estado", NULL);
    GKeyFile   *kf = load_kf(estado);
    GHashTable *full = scan_dir(dir, "cur"), *hdrs = scan_dir(dir, ".encabezados");
    char      **uids = g_strsplit(uidset, ",", -1);
    int         i;

    for (i = 0; uids[i]; i++) {
        guint32     uid = (guint32) strtoul(uids[i], NULL, 10);
        const char *f;
        if ((f = g_hash_table_lookup(full, GUINT_TO_POINTER(uid)))) {
            char *p = g_build_filename(dir, "cur", f, NULL);
            g_unlink(p);
            g_free(p);
        }
        if ((f = g_hash_table_lookup(hdrs, GUINT_TO_POINTER(uid)))) {
            char *p = g_build_filename(dir, ".encabezados", f, NULL);
            g_unlink(p);
            g_free(p);
        }
        g_key_file_remove_key(kf, "marcas", uids[i], NULL);
    }
    save_kf(kf, estado);
    g_strfreev(uids);
    g_hash_table_destroy(full);
    g_hash_table_destroy(hdrs);
    g_key_file_free(kf);
    g_free(estado);
}

static void
refresh_unread(Worker *w, const char *folder)
{
    guint unseen = 0;
    if (folder && imap_status_unseen(w->conn, folder, &unseen, NULL))
        set_folder_unread(w->id, folder, unseen);
}

static gboolean
do_move(Worker *w, const char *folder, const char *uidset, const char *dest, GError **err)
{
    char    *dir = mailsync_cache_dir(w->id, folder);
    gboolean ok = FALSE;

    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err))
        goto out;
    ok = dest ? imap_move(w->conn, uidset, dest, err) : imap_delete(w->conn, uidset, err);
    if (!ok && w->conn) {
        /* que la ventana lo diga y vuelva a mostrar los mensajes; si el
         * servidor informa la cuota, va también (suele ser la causa) */
        SyncEvent *ev = g_new0(SyncEvent, 1);
        guint64    used = 0, limit = 0;
        ev->type = SYNC_EV_MOVE_FAILED;
        ev->account = g_strdup(w->id);
        ev->folder = g_strdup(folder);
        ev->path = g_strdup(dest);
        ev->uidset = g_strdup(uidset);
        ev->text = g_strdup(err && *err ? (*err)->message : _("Unknown error"));
        if (imap_quota(w->conn, &used, &limit)) {
            ev->uid = (guint32) MIN(used * 1000 / limit, 1000);
            netlog(NETLOG_INFO, "IMAP", _("Quota: %llu of %llu KiB used"),
                   (unsigned long long) used, (unsigned long long) limit);
        }
        g_idle_add(dispatch, ev);
    }
    if (ok) {
        local_forget(dir, uidset);
        refresh_unread(w, folder);
        refresh_unread(w, dest);
        emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
        if (dest) {
            /* traer a la caché lo movido, así la carpeta destino ya lo muestra */
            GError *e2 = NULL;
            do_folder(w, dest, &e2);
            g_clear_error(&e2);
        }
    }
    emit(SYNC_EV_FOLDER, w->id, folder, 0, NULL, NULL);
out:
    g_free(dir);
    return ok;
}

/* ---------- trabajo: crear, borrar, renombrar y vaciar carpetas ---------- */

static gint
sort_longest_first(gconstpointer a, gconstpointer b)
{
    return (int) strlen(*(char *const *) b) - (int) strlen(*(char *const *) a);
}

/* Borra una carpeta de la caché con todo lo que tiene */
static void
remove_tree(const char *path)
{
    GDir       *d = g_dir_open(path, 0, NULL);
    const char *n;

    if (d) {
        while ((n = g_dir_read_name(d))) {
            char *p = g_build_filename(path, n, NULL);
            if (g_file_test(p, G_FILE_TEST_IS_DIR) && !g_file_test(p, G_FILE_TEST_IS_SYMLINK))
                remove_tree(p);
            else
                g_remove(p);
            g_free(p);
        }
        g_dir_close(d);
    }
    g_rmdir(path);
}

/* Carpetas conocidas (de la última lista) que son 'raw' o están adentro,
 * de la más profunda a la menos */
static GPtrArray *
folder_and_children(Worker *w, const char *raw)
{
    char      *f = folders_file(w->id);
    GKeyFile  *kf = load_kf(f);
    char     **groups = g_key_file_get_groups(kf, NULL);
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    char      *sep = NULL;
    char      *prefix;
    int        i;

    {
        char *g = group_of(raw);
        sep = g_key_file_get_string(kf, g, "separador", NULL);
        g_free(g);
    }
    prefix = g_strconcat(raw, sep && *sep ? sep : "/", NULL);
    for (i = 0; groups[i]; i++) {
        char *r = raw_of(groups[i]);
        if (!strcmp(r, raw) || g_str_has_prefix(r, prefix))
            g_ptr_array_add(out, r);
        else
            g_free(r);
    }
    /* más largo primero: los hijos antes que el padre */
    g_ptr_array_sort(out, (GCompareFunc) sort_longest_first);
    if (!out->len)
        g_ptr_array_add(out, g_strdup(raw));
    g_free(prefix);
    g_free(sep);
    g_strfreev(groups);
    g_key_file_free(kf);
    g_free(f);
    return out;
}

static gboolean
leave_folder(Worker *w, const char *raw, GError **err)
{
    /* no se borra ni se renombra la carpeta abierta: se pasa a la Entrada */
    if (w->selected && (!strcmp(w->selected, raw) || g_str_has_prefix(w->selected, raw)) &&
        g_ascii_strcasecmp(raw, "INBOX"))
        return select_folder(w, "INBOX", NULL, err);
    return TRUE;
}

static gboolean
do_mkdir(Worker *w, const char *raw, GError **err)
{
    GError *e2 = NULL;
    if (!imap_create(w->conn, raw, err))
        return FALSE;
    netlog(NETLOG_INFO, "IMAP", _("Folder created: %s"), raw);
    {
        char *n = imap_mutf7_to_utf8(raw);
        emit_status(w->id, _("Folder «%s» created"), n);
        g_free(n);
    }
    do_folders(w, &e2);
    g_clear_error(&e2);
    return TRUE;
}

static gboolean
do_rmdir(Worker *w, const char *raw, GError **err)
{
    GPtrArray *all = folder_and_children(w, raw);
    gboolean   ok = TRUE;
    GError    *e2 = NULL;
    guint      i;

    if (!leave_folder(w, raw, err)) {
        g_ptr_array_free(all, TRUE);
        return FALSE;
    }
    for (i = 0; i < all->len && ok; i++) {
        const char *r = all->pdata[i];
        ok = imap_delete_mailbox(w->conn, r, err);
        if (ok) {
            char *dir = mailsync_cache_dir(w->id, r);
            remove_tree(dir);
            g_free(dir);
        }
    }
    g_ptr_array_free(all, TRUE);
    do_folders(w, &e2);
    g_clear_error(&e2);
    if (ok) {
        char *n = imap_mutf7_to_utf8(raw);
        emit_status(w->id, _("Folder «%s» deleted"), n);
        g_free(n);
    }
    return ok;
}

static gboolean
do_rename(Worker *w, const char *from, const char *to, GError **err)
{
    GPtrArray *all = folder_and_children(w, from);
    GError    *e2 = NULL;
    guint      i;

    if (!leave_folder(w, from, err) || !imap_rename(w->conn, from, to, err)) {
        g_ptr_array_free(all, TRUE);
        return FALSE;
    }
    /* la caché se renombra también (las subcarpetas son carpetas aparte
     * en la caché): así no se baja todo de nuevo */
    for (i = 0; i < all->len; i++) {
        const char *r = all->pdata[i];
        char *nr = g_strconcat(to, r + strlen(from), NULL);
        char *a = mailsync_cache_dir(w->id, r), *b = mailsync_cache_dir(w->id, nr);
        if (g_file_test(a, G_FILE_TEST_IS_DIR) && !g_file_test(b, G_FILE_TEST_EXISTS))
            g_rename(a, b);
        g_free(a); g_free(b); g_free(nr);
    }
    g_ptr_array_free(all, TRUE);
    do_folders(w, &e2);
    g_clear_error(&e2);
    {
        char *n = imap_mutf7_to_utf8(to);
        emit_status(w->id, _("Folder renamed to «%s»"), n);
        g_free(n);
    }
    return TRUE;
}

/* Pasa todos los mensajes de 'from' a 'to' y borra 'from' (para unir
 * una «Entrada/Sent» con la «Sent» de primer nivel) */
static gboolean
do_merge(Worker *w, const char *from, const char *to, GError **err)
{
    ImapSelect sel;
    GError    *e2 = NULL;
    char      *dir, *n;

    if (!leave_folder(w, from, err) || !select_folder(w, from, &sel, err))
        return FALSE;
    if (sel.exists && !imap_move(w->conn, "1:*", to, err))
        return FALSE;
    if (!select_folder(w, "INBOX", NULL, err) || !imap_delete_mailbox(w->conn, from, err))
        return FALSE;
    dir = mailsync_cache_dir(w->id, from);
    remove_tree(dir);
    g_free(dir);
    do_folders(w, &e2);
    g_clear_error(&e2);
    do_folder(w, to, &e2);
    g_clear_error(&e2);
    n = imap_mutf7_to_utf8(to);
    emit_status(w->id, ngettext("%u message moved to «%s»", "%u messages moved to «%s»",
                                sel.exists), sel.exists, n);
    g_free(n);
    return TRUE;
}

static gboolean
do_empty(Worker *w, const char *raw, GError **err)
{
    ImapSelect sel;
    char      *dir;

    if (!select_folder(w, raw, &sel, err))
        return FALSE;
    if (sel.exists && !imap_delete(w->conn, "1:*", err))
        return FALSE;
    dir = mailsync_cache_dir(w->id, raw);
    remove_tree(dir);
    g_free(dir);
    refresh_unread(w, raw);
    emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
    emit(SYNC_EV_FOLDER, w->id, raw, 0, NULL, NULL);
    {
        char *n = imap_mutf7_to_utf8(raw);
        emit_status(w->id, _("«%s» emptied"), n);
        g_free(n);
    }
    return TRUE;
}

/* Borra los mensajes de 'folder' que tengan ese encabezado (borradores
 * viejos de la misma redacción). 'flags' lleva «encabezado\nvalor». */
static gboolean
do_delete_hdr(Worker *w, const char *folder, const char *hv, GError **err)
{
    char   **p = g_strsplit(hv, "\n", 2);
    char    *uids;
    gboolean ok = FALSE;

    if (!p[0] || !p[1])
        goto out;
    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err))
        goto out;
    uids = imap_search_header(w->conn, p[0], p[1], err);
    if (uids) {
        ok = !*uids || imap_delete(w->conn, uids, err);
        if (ok && *uids) {
            char *dir = mailsync_cache_dir(w->id, folder);
            local_forget(dir, uids);
            g_free(dir);
            emit(SYNC_EV_FOLDER, w->id, folder, 0, NULL, NULL);
        }
        g_free(uids);
    }
out:
    g_strfreev(p);
    return ok;
}

/* ---------- trabajo: copiar dentro de la cuenta ---------- */

static gboolean
do_copy(Worker *w, const char *folder, const char *uidset, const char *dest, GError **err)
{
    gboolean ok;

    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err))
        return FALSE;
    ok = imap_copy(w->conn, uidset, dest, err);
    if (ok) {
        GError *e2 = NULL;
        refresh_unread(w, dest);
        emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
        do_folder(w, dest, &e2);   /* que la carpeta destino ya lo muestre */
        g_clear_error(&e2);
    }
    return ok;
}

/* ---------- trabajo: copiar o mover a otra cuenta o a una carpeta local ---------- */

typedef struct {
    GArray    *uids;
    GPtrArray *data;    /* GBytes* */
} Fetched;

static void
collect_full(guint32 uid, GBytes *data, gpointer user)
{
    Fetched *f = user;
    g_array_append_val(f->uids, uid);
    g_ptr_array_add(f->data, g_bytes_ref(data));
}

typedef struct {
    char    *dest_acc, *dest, *src_acc, *src_folder;
    guint32  uid;
    gboolean move;
    GBytes  *data;
} QueueAppend;

/* En el hilo principal: encargar el APPEND al hilo de la cuenta destino */
static gboolean
queue_append_idle(gpointer p)
{
    QueueAppend *q = p;
    Job         *j = g_new0(Job, 1);

    j->type = JOB_APPEND;
    j->folder = g_strdup(q->dest);
    j->flags = g_strdup("\\Seen");
    j->data = q->data;
    if (q->move) {
        j->after_acc = g_strdup(q->src_acc);
        j->after_folder = g_strdup(q->src_folder);
        j->after_uid = q->uid;
    }
    if (!mailsync_running(q->dest_acc))
        emit(SYNC_EV_ERROR, q->src_acc, NULL, 0, NULL,
             _("The destination account is not connected: nothing was copied"));
    push_job(q->dest_acc, j);
    g_free(q->dest_acc); g_free(q->dest); g_free(q->src_acc); g_free(q->src_folder);
    g_free(q);
    return FALSE;
}

static gboolean
do_transfer(Worker *w, Job *j, GError **err)
{
    Fetched  f;
    gboolean ok;
    guint    i;
    GString *done = g_string_new(NULL);

    if (g_strcmp0(w->selected, j->folder) != 0 && !select_folder(w, j->folder, NULL, err))
        return FALSE;
    f.uids = g_array_new(FALSE, FALSE, sizeof(guint32));
    f.data = g_ptr_array_new_with_free_func((GDestroyNotify) g_bytes_unref);
    {
        char  **parts = g_strsplit(j->uidset, ",", -1);
        GArray *want = g_array_new(FALSE, FALSE, sizeof(guint32));
        int     k;
        for (k = 0; parts[k]; k++) {
            guint32 u = (guint32) strtoul(parts[k], NULL, 10);
            if (u)
                g_array_append_val(want, u);
        }
        g_strfreev(parts);
        emit_status(w->id, _("Downloading %u messages to copy…"), want->len);
        ok = imap_fetch_many(w->conn, (guint32 *) want->data, want->len, FALSE,
                             collect_full, &f, err);
        g_array_free(want, TRUE);
    }
    for (i = 0; ok && i < f.uids->len; i++) {
        guint32 uid = g_array_index(f.uids, guint32, i);
        GBytes *data = f.data->pdata[i];
        if (!j->dest_acc) {
            /* carpeta local: se escribe acá mismo */
            char *p = local_store_bytes(j->dest, data, "S");
            if (p) {
                g_string_append_printf(done, "%s%u", done->len ? "," : "", uid);
                g_free(p);
            }
        } else {
            QueueAppend *q = g_new0(QueueAppend, 1);
            q->dest_acc = g_strdup(j->dest_acc);
            q->dest = g_strdup(j->dest);
            q->src_acc = g_strdup(w->id);
            q->src_folder = g_strdup(j->folder);
            q->uid = uid;
            q->move = j->seen;
            q->data = g_bytes_ref(data);
            g_idle_add(queue_append_idle, q);
        }
    }
    /* a carpeta local y moviendo: borrar del servidor lo que se guardó */
    if (ok && !j->dest_acc && j->seen && done->len) {
        char *dir = mailsync_cache_dir(w->id, j->folder);
        ok = imap_delete(w->conn, done->str, err);
        if (ok)
            local_forget(dir, done->str);
        g_free(dir);
        refresh_unread(w, j->folder);
        emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
        emit(SYNC_EV_FOLDER, w->id, j->folder, 0, NULL, NULL);
    }
    if (ok)
        emit_status(w->id, j->seen ? _("%u messages moved") : _("%u messages copied"),
                    f.uids->len);
    g_string_free(done, TRUE);
    g_array_free(f.uids, TRUE);
    g_ptr_array_free(f.data, TRUE);
    return ok;
}

/* ---------- trabajo: la respuesta a un mensaje, en Enviados ---------- */

static char *
cached_full_path(const char *dir, guint32 uid)
{
    GHashTable *full = scan_dir(dir, "cur");
    const char *n = g_hash_table_lookup(full, GUINT_TO_POINTER(uid));
    char       *p = n ? g_build_filename(dir, "cur", n, NULL) : NULL;
    g_hash_table_destroy(full);
    return p;
}

static gboolean
do_find_reply(Worker *w, const char *folder, const char *msgid, GError **err)
{
    static const char *hdrs[] = { "In-Reply-To", "References" };
    char    *uids = NULL, *path = NULL, *dir;
    guint32  best = 0;
    guint    h;

    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err))
        return FALSE;
    for (h = 0; h < G_N_ELEMENTS(hdrs) && !best; h++) {
        char **v;
        int    i;
        uids = imap_search_header(w->conn, hdrs[h], msgid, err);
        if (!uids)
            return FALSE;
        v = g_strsplit(uids, ",", -1);
        for (i = 0; v[i]; i++)   /* la más nueva */
            best = MAX(best, (guint32) g_ascii_strtoull(v[i], NULL, 10));
        g_strfreev(v);
        g_clear_pointer(&uids, g_free);
    }
    dir = mailsync_cache_dir(w->id, folder);
    if (best) {
        path = cached_full_path(dir, best);
        if (!path && do_body(w, folder, best, err))
            path = cached_full_path(dir, best);
    }
    emit(SYNC_EV_REPLY, w->id, folder, best, path, msgid);
    g_free(path);
    g_free(dir);
    return TRUE;
}

/* ---------- trabajo: buscar en el contenido (lo hace el servidor) ---------- */

static gboolean
do_search(Worker *w, const char *folder, const char *text, GError **err)
{
    char *uids;

    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err))
        return FALSE;
    uids = imap_search_body(w->conn, text, err);
    if (!uids)
        return FALSE;
    emit(SYNC_EV_SEARCH, w->id, folder, 0, uids, text);
    g_free(uids);
    return TRUE;
}

/* ---------- trabajo: guardar un mensaje en una carpeta ---------- */

/* Pedido para el hilo principal: borrar un mensaje en otra cuenta (el
 * paso final de mover entre cuentas, cuando el destino ya lo guardó) */
typedef struct {
    char   *acc, *folder;
    guint32 uid;
} AfterDelete;

static gboolean
after_delete_idle(gpointer data)
{
    AfterDelete *ad = data;
    char         u[16];
    g_snprintf(u, sizeof u, "%u", ad->uid);
    mailsync_move(ad->acc, ad->folder, u, NULL);
    g_free(ad->acc);
    g_free(ad->folder);
    g_free(ad);
    return FALSE;
}

static gboolean do_folders(Worker *w, GError **err);

/* Carpeta de uso especial (\Sent o \Drafts); si el servidor no tiene, se
 * crea («Sent», «Drafts», dentro de la Entrada en servidores donde todo
 * cuelga de ella), así las copias quedan en el servidor y se ven en el
 * árbol */
static char *
ensure_special(Worker *w, const char *special, GError **err)
{
    char      *raw;
    GPtrArray *fl;
    char       delim = '/';
    gboolean   under_inbox = FALSE, top = FALSE;
    guint      i;
    char      *name;
    GError    *e2 = NULL;

    /* la lista guardada puede estar vieja (o no existir todavía): se
     * relee antes (un LIST, poco) */
    do_folders(w, &e2);
    g_clear_error(&e2);
    if ((raw = mailsync_special_folder(w->id, special)))
        return raw;
    fl = mailsync_cached_folders(w->id);
    for (i = 0; i < fl->len; i++) {
        SyncFolder *f = fl->pdata[i];
        if (f->delim)
            delim = f->delim;
        if (!g_ascii_strcasecmp(f->raw, "INBOX"))
            continue;
        if (!f->parent)
            top = TRUE;
        else if (!g_ascii_strncasecmp(f->raw, "INBOX", 5) && f->raw[5] == f->delim)
            under_inbox = TRUE;
    }
    g_ptr_array_free(fl, TRUE);
    name = !strcmp(special, "\\Sent") ? "Sent" : !strcmp(special, "\\Drafts") ? "Drafts" : "Trash";
    /* de primer nivel, como las de uso especial del servidor; si el
     * servidor no deja (todo cuelga de la Entrada), adentro de la Entrada */
    raw = g_strdup(name);
    if (imap_create(w->conn, raw, &e2)) {
        netlog(NETLOG_INFO, "IMAP", _("Folder created: %s"), raw);
    } else {
        netlog(NETLOG_INFO, "IMAP", "%s", e2 ? e2->message : "");
        g_clear_error(&e2);
        if (!top && under_inbox) {
            char *alt = g_strdup_printf("INBOX%c%s", delim, name);
            if (imap_create(w->conn, alt, &e2)) {
                g_free(raw);
                raw = alt;
                netlog(NETLOG_INFO, "IMAP", _("Folder created: %s"), raw);
            } else {
                g_free(alt);
                g_clear_error(&e2);
            }
        }
    }
    do_folders(w, &e2);
    g_clear_error(&e2);
    return raw;
}

/* Copias de mensajes enviados o borradores que quedaron en la PC porque la
 * cuenta no tenía Enviados/Borradores en el servidor (versiones
 * anteriores): se suben a la carpeta del servidor y se borran de acá. Solo
 * las que son de esta cuenta (por el remitente). */
static gboolean
do_local_copies(Worker *w, GError **err)
{
    static const char *sub[] = { "Enviados", "Borradores" };
    static const char *special[] = { "\\Sent", "\\Drafts" };
    guint moved = 0;
    int   s;

    if (!w->email || !*w->email)
        return TRUE;
    for (s = 0; s < 2; s++) {
        char       *dir = g_build_filename(g_get_user_data_dir(), "pelicanmail", "local", sub[s],
                                           "cur", NULL);
        GDir       *d = g_dir_open(dir, 0, NULL);
        const char *n;
        char       *folder = NULL;

        while (d && (n = g_dir_read_name(d))) {
            char  *p = g_build_filename(dir, n, NULL);
            char  *data = NULL;
            gsize  len;
            if (g_file_get_contents(p, &data, &len, NULL)) {
                /* el remitente está en los encabezados: alcanza con mirar ahí */
                char *end = g_strstr_len(data, len, "\r\n\r\n");
                char *end2 = g_strstr_len(data, len, "\n\n");
                gsize hl = end ? (gsize) (end - data) : end2 ? (gsize) (end2 - data) : len;
                char *hdr = g_ascii_strdown(data, hl);
                char *mail = g_ascii_strdown(w->email, -1);
                char *from = g_str_has_prefix(hdr, "from:") ? hdr : strstr(hdr, "\nfrom:");
                char *eol;
                gboolean mine = FALSE;
                if (from) {
                    if (*from == '\n')
                        from++;
                    eol = strchr(from, '\n');
                    if (eol)
                        *eol = '\0';
                    mine = strstr(from, mail) != NULL;
                }
                if (mine) {
                    GBytes *b = g_bytes_new_take(data, len);
                    const char *fl = strstr(n, ":2,");
                    char flags[32] = "";
                    data = NULL;
                    if (fl && strchr(fl, 'S'))
                        g_strlcat(flags, "\\Seen ", sizeof flags);
                    if (fl && strchr(fl, 'D'))
                        g_strlcat(flags, "\\Draft", sizeof flags);
                    g_strchomp(flags);
                    if (!folder)
                        folder = ensure_special(w, special[s], err);
                    if (folder && imap_append(w->conn, folder, flags, b, NULL)) {
                        g_unlink(p);
                        moved++;
                    }
                    g_bytes_unref(b);
                }
                g_free(mail);
                g_free(hdr);
            }
            g_free(data);
            g_free(p);
        }
        if (d)
            g_dir_close(d);
        if (folder) {
            GError *e2 = NULL;
            do_folder(w, folder, &e2);
            g_clear_error(&e2);
        }
        g_free(folder);
        g_free(dir);
    }
    if (moved) {
        netlog(NETLOG_INFO, "IMAP", _("%u local copies moved to the server"), moved);
        emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
    }
    return TRUE;
}

static gboolean
do_append(Worker *w, const char *folder, const char *flags, GBytes *data,
          const char *delete_after, Job *j, GError **err)
{
    gboolean ok = imap_append(w->conn, folder, flags, data, err);
    if (ok && delete_after)
        g_unlink(delete_after);
    if (ok && j->after_acc) {
        AfterDelete *ad = g_new0(AfterDelete, 1);
        ad->acc = g_strdup(j->after_acc);
        ad->folder = g_strdup(j->after_folder);
        ad->uid = j->after_uid;
        g_idle_add(after_delete_idle, ad);
    }
    if (ok) {
        GError *e2 = NULL;
        do_folder(w, folder, &e2);   /* que aparezca en la caché */
        g_clear_error(&e2);
    }
    return ok;
}

static gpointer
worker_main(gpointer data)
{
    Worker *w = data;

    for (;;) {
        Job      *j = g_async_queue_timeout_pop(w->queue, (guint64) IDLE_LOGOUT * G_USEC_PER_SEC);
        GError   *err = NULL;
        gboolean  ok = TRUE;
        int       attempt;

        if (!j) {               /* mucho rato sin trabajo: cortar la conexión */
            disconnect(w);
            continue;
        }
        if (j->type == JOB_QUIT) {
            job_free(j);
            break;
        }
        g_mutex_lock(&w->lock);
        netlog_set_who(w->label);
        g_mutex_unlock(&w->lock);
        /* primero lo que el usuario abrió */
        if (g_async_queue_length(w->urgent) > 0 && ensure_conn(w))
            service_urgent(w, NULL);
        if (j->type == JOB_NOP) {
            job_free(j);
            continue;
        }
        /* un reintento si se cayó la conexión en el medio */
        for (attempt = 0; attempt < 2; attempt++) {
            if (!ensure_conn(w)) {
                ok = FALSE;
                break;
            }
            switch (j->type) {
            case JOB_FOLDERS: ok = do_folders(w, &err); break;
            case JOB_FOLDER:  ok = do_folder(w, j->folder, &err); break;
            case JOB_BODY:    ok = do_body(w, j->folder, j->uid, &err); break;
            case JOB_SEEN: {
                char u[16];
                g_snprintf(u, sizeof u, "%u", j->uid);
                ok = do_flag(w, j->folder, u, 'S', j->seen, &err);
                break;
            }
            case JOB_FLAG:    ok = do_flag(w, j->folder, j->uidset, j->letter, j->seen, &err); break;
            case JOB_MOVE:    ok = do_move(w, j->folder, j->uidset, j->dest, &err); break;
            case JOB_DELETE:  ok = do_move(w, j->folder, j->uidset, NULL, &err); break;
            case JOB_SEARCH:   ok = do_search(w, j->folder, j->flags, &err); break;
            case JOB_FIND_REPLY: ok = do_find_reply(w, j->folder, j->flags, &err); break;
            case JOB_COPY:     ok = do_copy(w, j->folder, j->uidset, j->dest, &err); break;
            case JOB_TRANSFER: ok = do_transfer(w, j, &err); break;
            case JOB_DELETE_HDR: ok = do_delete_hdr(w, j->folder, j->flags, &err); break;
            case JOB_APPEND:  ok = do_append(w, j->folder, j->flags, j->data, j->delete_after, j, &err); break;
            case JOB_MKDIR:   ok = do_mkdir(w, j->folder, &err); break;
            case JOB_RMDIR:   ok = do_rmdir(w, j->folder, &err); break;
            case JOB_RENAME:  ok = do_rename(w, j->folder, j->dest, &err); break;
            case JOB_EMPTY:   ok = do_empty(w, j->folder, &err); break;
            case JOB_APPEND_SPECIAL: {
                char *f = ensure_special(w, j->folder, &err);
                ok = f && do_append(w, f, j->flags, j->data, NULL, j, &err);
                g_free(f);
                break;
            }
            case JOB_LOCAL_COPIES: ok = do_local_copies(w, &err); break;
            case JOB_MERGE:   ok = do_merge(w, j->folder, j->dest, &err); break;
            default: break;
            }
            if (ok || (err && err->domain == IMAP_ERROR &&
                       (err->code == IMAP_ERROR_NO || err->code == IMAP_ERROR_BAD)))
                break;   /* éxito, o el servidor dijo que no: no reintentar */
            disconnect(w);
            if (attempt == 0)
                g_clear_error(&err);
        }
        if (!ok && err) {
            netlog(NETLOG_ERROR, "IMAP", "%s", err->message);
            if (j->type == JOB_MKDIR || j->type == JOB_RMDIR || j->type == JOB_RENAME ||
                j->type == JOB_EMPTY || j->type == JOB_MERGE) {
                /* la ventana lo muestra en un aviso: lo pidió el usuario */
                static const char *op[] = { [JOB_MKDIR] = "crear", [JOB_RMDIR] = "borrar",
                                            [JOB_RENAME] = "renombrar", [JOB_EMPTY] = "vaciar",
                                            [JOB_MERGE] = "unir" };
                emit(SYNC_EV_FOLDER_FAILED, w->id, j->folder, 0, op[j->type], err->message);
            } else {
                emit(SYNC_EV_ERROR, w->id, j->folder, j->uid, NULL, err->message);
            }
        }
        if (j->report)
            emit(SYNC_EV_DONE, w->id, j->folder, ok, NULL,
                 ok ? NULL : err ? err->message : _("Could not connect"));
        g_clear_error(&err);
        job_free(j);
    }
    disconnect(w);
    return NULL;
}

/* ====================================================================
 * API (hilo principal)
 * ==================================================================== */

static void
worker_free(Worker *w)
{
    Job *q = g_new0(Job, 1);
    q->type = JOB_QUIT;
    g_async_queue_push(w->queue, q);
    g_thread_join(w->thread);
    g_async_queue_unref(w->queue);
    g_async_queue_unref(w->urgent);
    g_mutex_clear(&w->lock);
    if (w->pass) memset(w->pass, 0, strlen(w->pass));
    g_free(w->label);
    g_free(w->email);
    g_free(w->id); g_free(w->host); g_free(w->user); g_free(w->pass); g_free(w->tls_fpr);
    g_free(w->selected);
    g_free(w);
}

void
mailsync_init(SyncEventFunc func, gpointer data)
{
    handler = func;
    handler_data = data;
    if (!workers)
        workers = g_hash_table_new_full(g_str_hash, g_str_equal, NULL,
                                        (GDestroyNotify) worker_free);
}

void
mailsync_shutdown(void)
{
    if (workers) {
        g_hash_table_destroy(workers);   /* cada hilo hace LOGOUT y termina */
        workers = NULL;
    }
}

void
mailsync_start(const Account *a, const char *password)
{
    Worker *w = g_hash_table_lookup(workers, a->id);

    if (!w) {
        w = g_new0(Worker, 1);
        w->id = g_strdup(a->id);
        w->queue = g_async_queue_new_full((GDestroyNotify) job_free);
        w->urgent = g_async_queue_new_full((GDestroyNotify) job_free);
        g_mutex_init(&w->lock);
        g_hash_table_insert(workers, w->id, w);
        w->thread = g_thread_new("pelicanmail-imap", worker_main, w);
    }
    g_mutex_lock(&w->lock);
    g_free(w->host); g_free(w->user); g_free(w->tls_fpr);
    if (w->pass) memset(w->pass, 0, strlen(w->pass));
    g_free(w->pass);
    w->host = g_strdup(a->in_server);
    w->port = a->in_port;
    w->sec = a->in_security;
    w->user = g_strdup(a->in_user);
    w->pass = g_strdup(password);
    w->tls_fpr = g_strdup(a->tls_fpr);
    g_free(w->label);
    w->label = g_strdup(a->name && *a->name ? a->name : a->email);
    g_free(w->email);
    w->email = g_strdup(a->email);
    w->failed = FALSE;   /* datos nuevos: se puede volver a intentar */
    g_mutex_unlock(&w->lock);
    if (!w->local_checked) {
        w->local_checked = TRUE;
        push(a->id, JOB_LOCAL_COPIES, NULL, 0, FALSE);
    }
}

void
mailsync_stop(const char *id)
{
    if (workers)
        g_hash_table_remove(workers, id);
}

gboolean
mailsync_running(const char *id)
{
    return workers && g_hash_table_contains(workers, id);
}

void mailsync_sync_folders(const char *acc) { push(acc, JOB_FOLDERS, NULL, 0, FALSE); }
void mailsync_sync_folder(const char *acc, const char *f) { push(acc, JOB_FOLDER, f, 0, FALSE); }
void mailsync_create_folder(const char *acc, const char *raw) { push(acc, JOB_MKDIR, raw, 0, FALSE); }
void mailsync_delete_folder(const char *acc, const char *raw) { push(acc, JOB_RMDIR, raw, 0, FALSE); }
void mailsync_empty_folder(const char *acc, const char *raw) { push(acc, JOB_EMPTY, raw, 0, FALSE); }

void
mailsync_merge_folder(const char *acc, const char *from, const char *to)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_MERGE;
    j->folder = g_strdup(from);
    j->dest = g_strdup(to);
    push_job(acc, j);
}

void
mailsync_rename_folder(const char *acc, const char *from, const char *to)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_RENAME;
    j->folder = g_strdup(from);
    j->dest = g_strdup(to);
    push_job(acc, j);
}

void
mailsync_check(const char *acc, const char *folder)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_FOLDER;
    j->folder = g_strdup(folder);
    j->report = TRUE;
    push_job(acc, j);
}
/* Un mensaje que el usuario abrió: no espera a que termine la
 * sincronización de una carpeta grande; el hilo lo atiende entre tandas */
void
mailsync_fetch_body(const char *acc, const char *f, guint32 uid)
{
    Worker *w = workers ? g_hash_table_lookup(workers, acc) : NULL;
    Job    *j, *nop;

    if (!w)
        return;
    j = g_new0(Job, 1);
    j->type = JOB_BODY;
    j->folder = g_strdup(f);
    j->uid = uid;
    g_async_queue_push(w->urgent, j);
    nop = g_new0(Job, 1);   /* por si el hilo está esperando trabajo */
    nop->type = JOB_NOP;
    g_async_queue_push_front(w->queue, nop);
}
void mailsync_set_seen(const char *acc, const char *f, guint32 uid, gboolean seen) { push(acc, JOB_SEEN, f, uid, seen); }

void
mailsync_set_flag(const char *acc, const char *folder, const char *uidset, char letter,
                  gboolean on)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_FLAG;
    j->folder = g_strdup(folder);
    j->uidset = g_strdup(uidset);
    j->letter = letter;
    j->seen = on;
    push_job(acc, j);
}

void
mailsync_move(const char *acc, const char *folder, const char *uidset, const char *dest)
{
    Job *j = g_new0(Job, 1);
    j->type = dest ? JOB_MOVE : JOB_DELETE;
    j->folder = g_strdup(folder);
    j->uidset = g_strdup(uidset);
    j->dest = g_strdup(dest);
    push_job(acc, j);
}

void
mailsync_append_special(const char *acc, const char *special, const char *flags, GBytes *data)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_APPEND_SPECIAL;
    j->folder = g_strdup(special);
    j->flags = g_strdup(flags);
    j->data = g_bytes_ref(data);
    push_job(acc, j);
}

void
mailsync_append(const char *acc, const char *folder, const char *flags, GBytes *data)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_APPEND;
    j->folder = g_strdup(folder);
    j->flags = g_strdup(flags);
    j->data = g_bytes_ref(data);
    push_job(acc, j);
}

void
mailsync_search(const char *acc, const char *folder, const char *text)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_SEARCH;
    j->folder = g_strdup(folder);
    j->flags = g_strdup(text);
    push_job(acc, j);
}

void
mailsync_find_reply(const char *acc, const char *sent, const char *msgid)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_FIND_REPLY;
    j->folder = g_strdup(sent);
    j->flags = g_strdup(msgid);
    push_job(acc, j);
}

void
mailsync_copy(const char *acc, const char *folder, const char *uidset, const char *dest)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_COPY;
    j->folder = g_strdup(folder);
    j->uidset = g_strdup(uidset);
    j->dest = g_strdup(dest);
    push_job(acc, j);
}

void
mailsync_transfer(const char *acc, const char *folder, const char *uidset,
                  const char *dest_acc, const char *dest, gboolean move)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_TRANSFER;
    j->folder = g_strdup(folder);
    j->uidset = g_strdup(uidset);
    j->dest_acc = g_strdup(dest_acc);
    j->dest = g_strdup(dest);
    j->seen = move;
    push_job(acc, j);
}

void
mailsync_append_move(const char *acc, const char *folder, const char *flags, GBytes *data,
                     const char *local_path)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_APPEND;
    j->folder = g_strdup(folder);
    j->flags = g_strdup(flags);
    j->data = g_bytes_ref(data);
    j->delete_after = g_strdup(local_path);
    push_job(acc, j);
}

void
mailsync_delete_by_header(const char *acc, const char *folder, const char *header,
                          const char *value)
{
    Job *j = g_new0(Job, 1);
    j->type = JOB_DELETE_HDR;
    j->folder = g_strdup(folder);
    j->flags = g_strconcat(header, "\n", value, NULL);
    push_job(acc, j);
}

/* Carpeta con ese uso especial (\Sent, \Trash, \Drafts), o una con
 * nombre típico si el servidor no marca usos especiales */
char *
mailsync_special_folder(const char *acc, const char *special)
{
    GPtrArray  *fl = mailsync_cached_folders(acc);
    const char *names_sent[] = { "Sent", "Enviados", "Sent Items", "Sent Messages",
                                 "INBOX.Sent", "INBOX.Enviados", "Elementos enviados", NULL };
    const char *names_trash[] = { "Trash", "Papelera", "Deleted Items", "Deleted Messages",
                                  "INBOX.Trash", "INBOX.Papelera", "Elementos eliminados", NULL };
    const char *names_drafts[] = { "Drafts", "Borradores", "INBOX.Drafts",
                                   "INBOX.Borradores", NULL };
    const char **names = !strcmp(special, "\\Sent") ? names_sent
                       : !strcmp(special, "\\Trash") ? names_trash : names_drafts;
    char       *found = NULL;
    guint       i;
    int         k;

    for (i = 0; i < fl->len && !found; i++) {
        SyncFolder *f = fl->pdata[i];
        if (f->special && !strcmp(f->special, special))
            found = g_strdup(f->raw);
    }
    /* por nombre: primero las de primer nivel, después las de adentro */
    {
        int pass;
        for (pass = 0; pass < 2 && !found; pass++)
            for (k = 0; names[k] && !found; k++)
                for (i = 0; i < fl->len && !found; i++) {
                    SyncFolder *f = fl->pdata[i];
                    if ((pass == 0) != (f->parent == NULL))
                        continue;
                    if (!g_ascii_strcasecmp(f->raw, names[k]) ||
                        !g_ascii_strcasecmp(f->name, names[k]))
                        found = g_strdup(f->raw);
                }
    }
    g_ptr_array_free(fl, TRUE);
    return found;
}

/* ---------- lectura de la caché ---------- */

static void
sync_folder_free(SyncFolder *f)
{
    g_free(f->name); g_free(f->raw); g_free(f->parent); g_free(f->special);
    g_free(f);
}

static int
folder_rank(const SyncFolder *f)
{
    if (!g_ascii_strcasecmp(f->raw, "INBOX")) return 0;
    if (!f->special) return 10;
    if (!strcmp(f->special, "\\Drafts")) return 1;
    if (!strcmp(f->special, "\\Sent")) return 2;
    if (!strcmp(f->special, "\\Archive")) return 3;
    if (!strcmp(f->special, "\\Junk")) return 4;
    if (!strcmp(f->special, "\\Trash")) return 5;
    return 10;
}

/* Clave para ordenar un nombre de carpeta: sin los signos del principio
 * («[todos-fisica]», «{MPML}», «(viejo)» se ordenan por la letra), sin
 * distinguir mayúsculas y según el idioma */
char *
mailsync_folder_sort_key(const char *name)
{
    const char *p = name ? name : "";
    char       *f, *k;

    while (*p && !g_unichar_isalnum(g_utf8_get_char(p)))
        p = g_utf8_next_char(p);
    if (!*p)   /* todo signos: se usa tal cual */
        p = name ? name : "";
    f = g_utf8_casefold(p, -1);
    k = g_utf8_collate_key(f, -1);
    g_free(f);
    return k;
}

/* Cada carpeta se compara por la cadena de nombres desde la raíz, para que
 * las hijas queden debajo de su madre y entre hermanas por nombre */
typedef struct {
    SyncFolder *top;     /* ancestro de primer nivel (para el rango) */
    GPtrArray  *keys;    /* claves de cada tramo, de la raíz a la carpeta */
} FolderSort;

static GHashTable *fsort;   /* SyncFolder* -> FolderSort* (mientras se ordena) */

static gint
cmp_folders(gconstpointer a, gconstpointer b)
{
    const SyncFolder *x = *(SyncFolder * const *) a, *y = *(SyncFolder * const *) b;
    FolderSort       *fx = g_hash_table_lookup(fsort, x), *fy = g_hash_table_lookup(fsort, y);
    int               rx = folder_rank(fx->top), ry = folder_rank(fy->top);
    guint             i;

    if (rx != ry)
        return rx - ry;
    for (i = 0; i < fx->keys->len && i < fy->keys->len; i++) {
        int c = strcmp(fx->keys->pdata[i], fy->keys->pdata[i]);
        if (c)
            return c;
    }
    if (fx->keys->len != fy->keys->len)
        return (int) fx->keys->len - (int) fy->keys->len;   /* la madre primero */
    return strcmp(x->raw, y->raw);
}

static void
folder_sort_free(FolderSort *s)
{
    g_ptr_array_free(s->keys, TRUE);
    g_free(s);
}

static void
sort_folders(GPtrArray *out)
{
    GHashTable *by_raw = g_hash_table_new(g_str_hash, g_str_equal);
    guint       i;

    fsort = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify) folder_sort_free);
    for (i = 0; i < out->len; i++)
        g_hash_table_insert(by_raw, ((SyncFolder *) out->pdata[i])->raw, out->pdata[i]);
    for (i = 0; i < out->len; i++) {
        SyncFolder *f = out->pdata[i], *c = f;
        FolderSort *s = g_new0(FolderSort, 1);
        int         guard = 0;
        s->keys = g_ptr_array_new_with_free_func(g_free);
        while (c && guard++ < 64) {   /* de la carpeta hacia arriba */
            g_ptr_array_insert(s->keys, 0, mailsync_folder_sort_key(c->name));
            s->top = c;
            c = c->parent ? g_hash_table_lookup(by_raw, c->parent) : NULL;
        }
        g_hash_table_insert(fsort, f, s);
    }
    g_ptr_array_sort(out, cmp_folders);
    g_hash_table_destroy(fsort);
    fsort = NULL;
    g_hash_table_destroy(by_raw);
}

GPtrArray *
mailsync_cached_folders(const char *acc)
{
    char      *f = folders_file(acc);
    GKeyFile  *kf = load_kf(f);
    char     **groups = g_key_file_get_groups(kf, NULL);
    GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify) sync_folder_free);
    int        i;

    for (i = 0; groups[i]; i++) {
        SyncFolder *sf = g_new0(SyncFolder, 1);
        char       *name = g_key_file_get_string(kf, groups[i], "nombre", NULL);
        char       *sep = g_key_file_get_string(kf, groups[i], "separador", NULL);
        char        d = (sep && *sep) ? sep[0] : '/';
        const char *last;

        sf->raw = raw_of(groups[i]);
        sf->delim = d;
        sf->special = g_key_file_get_string(kf, groups[i], "especial", NULL);
        sf->noselect = g_key_file_get_boolean(kf, groups[i], "noselect", NULL);
        sf->unread = g_key_file_get_integer(kf, groups[i], "no_leidos", NULL);
        /* padre: lo que está antes del último separador, si existe */
        {
            const char *p = strrchr(sf->raw, d);
            if (p && p != sf->raw) {
                char *parent = g_strndup(sf->raw, p - sf->raw);
                char *pg = group_of(parent);
                if (g_key_file_has_group(kf, pg))
                    sf->parent = parent;
                else
                    g_free(parent);
                g_free(pg);
            }
        }
        last = name ? strrchr(name, d) : NULL;
        sf->name = g_strdup(last ? last + 1 : (name ? name : sf->raw));
        if (!g_ascii_strcasecmp(sf->raw, "INBOX")) {
            g_free(sf->name);
            sf->name = g_strdup(_("Inbox"));
        }
        g_free(name);
        g_free(sep);
        g_ptr_array_add(out, sf);
    }
    sort_folders(out);
    g_strfreev(groups);
    g_key_file_free(kf);
    g_free(f);
    return out;
}

static void
sync_entry_free(SyncEntry *e)
{
    g_free(e->path);
    g_free(e);
}

GPtrArray *
mailsync_cached_entries(const char *acc, const char *folder)
{
    char          *dir = mailsync_cache_dir(acc, folder);
    char          *estado = g_build_filename(dir, ".estado", NULL);
    GKeyFile      *kf = load_kf(estado);
    GHashTable    *full = scan_dir(dir, "cur");
    GHashTable    *hdrs = scan_dir(dir, ".encabezados");
    GPtrArray     *out = g_ptr_array_new_with_free_func((GDestroyNotify) sync_entry_free);
    GHashTableIter it;
    gpointer       k, v;

    g_hash_table_iter_init(&it, full);
    while (g_hash_table_iter_next(&it, &k, &v)) {
        SyncEntry *e = g_new0(SyncEntry, 1);
        e->uid = GPOINTER_TO_UINT(k);
        e->path = g_build_filename(dir, "cur", (char *) v, NULL);
        e->full = TRUE;
        e->seen = strchr(flags_of(v), 'S') != NULL;
        e->flagged = strchr(flags_of(v), 'F') != NULL;
        e->answered = strchr(flags_of(v), 'R') != NULL;
        g_ptr_array_add(out, e);
    }
    g_hash_table_iter_init(&it, hdrs);
    while (g_hash_table_iter_next(&it, &k, &v)) {
        SyncEntry *e;
        char       key[16], *fl;
        if (g_hash_table_contains(full, k))
            continue;
        e = g_new0(SyncEntry, 1);
        e->uid = GPOINTER_TO_UINT(k);
        e->path = g_build_filename(dir, ".encabezados", (char *) v, NULL);
        g_snprintf(key, sizeof key, "%u", e->uid);
        fl = g_key_file_get_string(kf, "marcas", key, NULL);
        e->seen = fl && strchr(fl, 'S');
        e->flagged = fl && strchr(fl, 'F');
        e->answered = fl && strchr(fl, 'R');
        g_free(fl);
        g_ptr_array_add(out, e);
    }
    g_hash_table_destroy(full);
    g_hash_table_destroy(hdrs);
    g_key_file_free(kf);
    g_free(estado);
    g_free(dir);
    return out;
}
