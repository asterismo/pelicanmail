/* mailsync.c - sincronización IMAP en segundo plano y caché local
 * PelicanMail - GPLv3 o posterior */
#include <stdlib.h>
#include <string.h>
#include <glib/gstdio.h>
#include "mailsync.h"
#include "imap.h"
#include "i18n.h"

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
    if (g_key_file_has_group(kf, folder)) {
        g_key_file_set_integer(kf, folder, "no_leidos", unread);
        save_kf(kf, f);
    }
    g_key_file_free(kf);
    g_free(f);
}

/* ====================================================================
 * Hilo por cuenta
 * ==================================================================== */

typedef enum { JOB_FOLDERS, JOB_FOLDER, JOB_BODY, JOB_SEEN, JOB_QUIT } JobType;

typedef struct {
    JobType  type;
    char    *folder;
    guint32  uid;
    gboolean seen;
} Job;

typedef struct {
    char           *id;
    GThread        *thread;
    GAsyncQueue    *queue;
    GMutex          lock;          /* protege los datos de conexión */
    char           *host, *user, *pass, *tls_fpr;
    int             port;
    AccountSecurity sec;
    /* solo los usa el hilo */
    ImapConn       *conn;
    char           *selected;
    gboolean        failed;        /* error de credenciales/certificado */
} Worker;

static GHashTable *workers;   /* id -> Worker* (hilo principal) */

static void
job_free(Job *j)
{
    g_free(j->folder);
    g_free(j);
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

        g_key_file_set_string(kf, fo->raw, "nombre", fo->name);
        g_key_file_set_string(kf, fo->raw, "separador", d);
        g_key_file_set_boolean(kf, fo->raw, "noselect", fo->noselect);
        if (fo->special)
            g_key_file_set_string(kf, fo->raw, "especial", fo->special);
        if (!fo->noselect && imap_status_unseen(w->conn, fo->raw, &unseen, NULL))
            g_key_file_set_integer(kf, fo->raw, "no_leidos", unseen);
        else
            g_key_file_set_integer(kf, fo->raw, "no_leidos",
                                   g_key_file_get_integer(old, fo->raw, "no_leidos", NULL));
    }
    save_kf(kf, f);
    g_key_file_free(kf);
    g_key_file_free(old);
    g_free(f);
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
    if (++fc->done % 20 == 0)
        emit_status(fc->w->id, _("Downloading %u of %u…"), fc->done, fc->total);
}

static void
save_hdr(guint32 uid, GBytes *data, gpointer user)
{
    FetchCtx *fc = user;
    char     *name = g_strdup_printf("%u", uid);
    g_free(write_atomic(fc->dir, ".encabezados", name, data));
    g_free(name);
    if (++fc->done % 50 == 0)
        emit_status(fc->w->id, _("Downloading headers: %u of %u…"), fc->done, fc->total);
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

    infos = sel.exists ? imap_fetch_infos(w->conn, err)
                       : g_ptr_array_new_with_free_func((GDestroyNotify) imap_msginfo_free);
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
        ok = imap_fetch_many(w->conn, (guint32 *) need_hdr->data, need_hdr->len, TRUE,
                             save_hdr, &fc, err);
        emit(SYNC_EV_FOLDER, w->id, folder, 0, NULL, NULL);
    }
    if (ok && need_full->len) {
        fc.done = 0; fc.total = need_full->len;
        ok = imap_fetch_many(w->conn, (guint32 *) need_full->data, need_full->len, FALSE,
                             save_full, &fc, err);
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

/* ---------- trabajo: marcar leído / no leído ---------- */

static gboolean
do_seen(Worker *w, const char *folder, guint32 uid, gboolean seen, GError **err)
{
    char       *dir = mailsync_cache_dir(w->id, folder);
    char       *estado = g_build_filename(dir, ".estado", NULL);
    GKeyFile   *kf;
    GHashTable *full;
    char        key[16], *old, *nf;
    const char *have;
    GString    *s;
    gboolean    ok;

    if (g_strcmp0(w->selected, folder) != 0 && !select_folder(w, folder, NULL, err)) {
        g_free(estado); g_free(dir);
        return FALSE;
    }
    ok = imap_store_seen(w->conn, uid, seen, err);
    if (ok) {
        const char *c;
        kf = load_kf(estado);
        g_snprintf(key, sizeof key, "%u", uid);
        old = g_key_file_get_string(kf, "marcas", key, NULL);
        s = g_string_new(NULL);
        for (c = "DFRST"; *c; c++) {   /* rehacer las marcas en orden */
            gboolean on = (*c == 'S') ? seen : (old && strchr(old, *c));
            if (on)
                g_string_append_c(s, *c);
        }
        nf = g_string_free(s, FALSE);
        g_key_file_set_string(kf, "marcas", key, nf);
        save_kf(kf, estado);
        g_key_file_free(kf);

        full = scan_dir(dir, "cur");
        have = g_hash_table_lookup(full, GUINT_TO_POINTER(uid));
        if (have) {
            char *nn = g_strdup_printf("%u:2,%s", uid, nf);
            char *a = g_build_filename(dir, "cur", have, NULL);
            char *b = g_build_filename(dir, "cur", nn, NULL);
            g_rename(a, b);
            g_free(a); g_free(b); g_free(nn);
        }
        g_hash_table_destroy(full);
        g_free(old);
        g_free(nf);
        {
            guint unseen = 0;
            if (imap_status_unseen(w->conn, folder, &unseen, NULL)) {
                set_folder_unread(w->id, folder, unseen);
                emit(SYNC_EV_FOLDERS, w->id, NULL, 0, NULL, NULL);
            }
        }
    }
    g_free(estado);
    g_free(dir);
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
            case JOB_SEEN:    ok = do_seen(w, j->folder, j->uid, j->seen, &err); break;
            default: break;
            }
            if (ok || (err && err->domain == IMAP_ERROR &&
                       (err->code == IMAP_ERROR_NO || err->code == IMAP_ERROR_BAD)))
                break;   /* éxito, o el servidor dijo que no: no reintentar */
            disconnect(w);
            if (attempt == 0)
                g_clear_error(&err);
        }
        if (!ok && err)
            emit(SYNC_EV_ERROR, w->id, j->folder, j->uid, NULL, err->message);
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
    g_mutex_clear(&w->lock);
    if (w->pass) memset(w->pass, 0, strlen(w->pass));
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
    w->failed = FALSE;   /* datos nuevos: se puede volver a intentar */
    g_mutex_unlock(&w->lock);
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
void mailsync_fetch_body(const char *acc, const char *f, guint32 uid) { push(acc, JOB_BODY, f, uid, FALSE); }
void mailsync_set_seen(const char *acc, const char *f, guint32 uid, gboolean seen) { push(acc, JOB_SEEN, f, uid, seen); }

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

static gint
cmp_folders(gconstpointer a, gconstpointer b)
{
    const SyncFolder *x = *(SyncFolder * const *) a, *y = *(SyncFolder * const *) b;
    int rx = folder_rank(x), ry = folder_rank(y);
    if (rx != ry)
        return rx - ry;
    return g_utf8_collate(x->raw, y->raw);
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

        sf->raw = g_strdup(groups[i]);
        sf->special = g_key_file_get_string(kf, groups[i], "especial", NULL);
        sf->noselect = g_key_file_get_boolean(kf, groups[i], "noselect", NULL);
        sf->unread = g_key_file_get_integer(kf, groups[i], "no_leidos", NULL);
        /* padre: lo que está antes del último separador, si existe */
        {
            const char *p = strrchr(sf->raw, d);
            if (p && p != sf->raw) {
                char *parent = g_strndup(sf->raw, p - sf->raw);
                if (g_key_file_has_group(kf, parent))
                    sf->parent = parent;
                else
                    g_free(parent);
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
    g_ptr_array_sort(out, cmp_folders);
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
