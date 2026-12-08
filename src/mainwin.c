/* mainwin.c - ventana principal: carpetas | lista / vista previa
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include <gdk/gdkkeysyms.h>
#include "mainwin.h"
#include "tbstyle.h"
#include "msgview.h"
#include "message.h"
#include "account.h"
#include "accountdlg.h"
#include "mailsync.h"
#include "imap.h"
#include "i18n.h"
#include "icons.h"
#include "compose.h"
#include "addrbook.h"
#include "localstore.h"

#define PELICANMAIL_VERSION "0.3.0"
#define LOAD_BATCH 40
#define ACCOUNT_PREFIX "cuenta:"   /* F_PATH de las filas de cuentas */
#define IMAP_PREFIX    "imap:"     /* F_PATH de carpetas IMAP: imap:<cuenta>\n<carpeta> */
#define POLL_SECONDS   300         /* revisar correo nuevo cada 5 minutos */

enum { F_NAME, F_PATH, F_ICON, F_N };
enum { L_ATTACH, L_CRYPTO, L_FROM, L_SUBJECT, L_DATESTR, L_DATE, L_PATH,
       L_SIZESTR, L_SIZE, L_NATT, L_CRYPTOK, L_UID, L_UNREAD, L_WEIGHT,
       L_FLAGGED, L_BG, L_N };

#define FLAG_BG "#FFF0D2"   /* fondo de los mensajes importantes */

enum { FILTER_SUBJECT = 1, FILTER_FROM = 2, FILTER_TO = 4, FILTER_BODY = 8 };
#define FILTER_DEFAULT (FILTER_SUBJECT | FILTER_FROM | FILTER_TO)

struct _MainWin {
    GtkWidget    *window;
    GtkWidget    *folder_view, *list_view, *status;
    GtkTreeStore *folders;
    GtkListStore *list;
    MsgView      *mv;
    char         *root;
    char         *current_path;   /* mensaje mostrado */
    /* carga incremental */
    GPtrArray    *pending;        /* rutas por leer */
    guint         pending_pos;
    guint         load_id;
    /* diseño */
    GtkWidget    *hpaned, *inner;     /* inner: vpaned o hpaned */
    GtkWidget    *list_box, *preview; /* lista y vista previa (se reubican) */
    int           layout;             /* LAYOUT_* */
    gboolean      show_preview;
    GtkWidget    *mi_preview, *mi_layout[2], *mi_thumbs;
    gboolean      show_thumbs;
    GtkTreeViewColumn *col_wide[4];   /* De, Asunto, Fecha, Tamaño */
    GtkTreeViewColumn *col_compact;   /* dos líneas, para 3 columnas */
    GtkTreeViewColumn *col_flag;      /* «!» importante */
    gboolean      drag_pending;       /* clic sobre una selección múltiple */
    /* filtro de la lista */
    GtkWidget    *filter_entry;
    char         *filter_text;        /* ya en minúsculas (casefold), o NULL */
    guint         filter_fields;      /* FILTER_SUBJECT | FILTER_FROM | ... */
    GHashTable   *filter_uids;        /* IMAP: UIDs que coinciden en el contenido */
    gboolean      filter_waiting;     /* esperando la búsqueda del servidor */
    guint         filter_timer;
    guint         filter_shown, filter_total;
    char         *filter_raw;         /* tal como se escribió (para el servidor) */
    ComposeMode   pending_compose;    /* responder/reenviar al llegar pending_uid */
    gboolean      syncing_menu;
    /* IMAP */
    char         *current_key;    /* fila del árbol mostrada */
    char         *imap_acc, *imap_folder;   /* carpeta IMAP mostrada */
    GHashTable   *entry_info;     /* ruta -> SyncEntry* de la carpeta IMAP */
    guint32       pending_uid;    /* mensaje que se está bajando para mostrar */
    guint32       reselect_uid;   /* reseleccionar tras recargar la lista */
    GHashTable   *session_pw;     /* cuenta -> contraseña escrita en esta sesión */
    guint         poll_id;
    gboolean      dialog_open;    /* hay un diálogo de error de cuenta abierto */
    gboolean      offline;        /* trabajar sin conexión */
    GtkWidget    *net_btn, *net_img;
};

enum { LAYOUT_CLASSIC = 0, LAYOUT_COLUMNS = 1 };

/* definidas más abajo */
static GtkToolItem *tool_button(GtkWidget *tb, const char *icon, const char *stock,
                                const char *label, const char *tip, GCallback cb, MainWin *mw);
static void     delete_refs(MainWin *mw, GList *refs);
static void     refs_free(GList *refs);
static void     start_compose(MainWin *mw, ComposeMode mode);
static gboolean in_drafts_folder(MainWin *mw);
static void     filter_reset(MainWin *mw);

/* ---------- utilidades ---------- */

static void
set_status(MainWin *mw, const char *fmt, ...)
{
    va_list ap;
    char   *s;

    va_start(ap, fmt);
    s = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    gtk_statusbar_pop(GTK_STATUSBAR(mw->status), 0);
    gtk_statusbar_push(GTK_STATUSBAR(mw->status), 0, s);
    g_free(s);
}

static gboolean
is_maildir(const char *dir)
{
    char    *cur = g_build_filename(dir, "cur", NULL);
    char    *nw = g_build_filename(dir, "new", NULL);
    gboolean r = g_file_test(cur, G_FILE_TEST_IS_DIR) && g_file_test(nw, G_FILE_TEST_IS_DIR);
    g_free(cur);
    g_free(nw);
    return r;
}

/* ---------- árbol de carpetas ---------- */

static gint
cmp_names(gconstpointer a, gconstpointer b)
{
    return g_utf8_collate(*(char * const *) a, *(char * const *) b);
}

static void
add_subfolders(MainWin *mw, GtkTreeIter *parent, const char *dir, int depth)
{
    GDir       *d;
    const char *e;
    GPtrArray  *names;
    guint       i;

    if (depth > 4 || !(d = g_dir_open(dir, 0, NULL)))
        return;
    names = g_ptr_array_new_with_free_func(g_free);
    while ((e = g_dir_read_name(d))) {
        /* ocultos: se ignoran salvo carpetas Maildir++ (.Enviados) */
        char *full = g_build_filename(dir, e, NULL);
        if (g_file_test(full, G_FILE_TEST_IS_DIR) &&
            strcmp(e, "cur") && strcmp(e, "new") && strcmp(e, "tmp") &&
            (e[0] != '.' || is_maildir(full)))
            g_ptr_array_add(names, g_strdup(e));
        g_free(full);
    }
    g_dir_close(d);
    g_ptr_array_sort(names, cmp_names);

    for (i = 0; i < names->len; i++) {
        const char *n = g_ptr_array_index(names, i);
        char       *full = g_build_filename(dir, n, NULL);
        GtkTreeIter it;
        const char *shown = (n[0] == '.') ? n + 1 : n;   /* Maildir++ */

        char       *esc = g_markup_escape_text(shown, -1);
        gtk_tree_store_append(mw->folders, &it, parent);
        gtk_tree_store_set(mw->folders, &it, F_NAME, esc, F_PATH, full,
                           F_ICON, GTK_STOCK_DIRECTORY, -1);
        g_free(esc);
        add_subfolders(mw, &it, full, depth + 1);
        g_free(full);
    }
    g_ptr_array_free(names, TRUE);
}

/* Las cuentas van arriba del árbol; sus carpetas llegan con IMAP/POP3 */
static void
add_account_rows(MainWin *mw)
{
    GPtrArray *arr = accounts_get();
    guint      i;

    for (i = 0; i < arr->len; i++) {
        Account    *a = arr->pdata[i];
        GtkTreeIter it;
        char       *key = g_strconcat(ACCOUNT_PREFIX, a->id, NULL);
        char       *esc = g_markup_escape_text(a->name, -1);
        char       *label = !a->enabled
                             ? g_strdup_printf("<span foreground='#999999'>%s</span> "
                                               "<small>(%s)</small>", esc, _("disabled"))
                             : a->is_default ? g_strdup_printf("%s ★", esc) : g_strdup(esc);
        GPtrArray  *fl = mailsync_cached_folders(a->id);
        GHashTable *iters = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
        guint       j;

        gtk_tree_store_append(mw->folders, &it, NULL);
        gtk_tree_store_set(mw->folders, &it, F_NAME, label, F_PATH, key,
                           F_ICON, GTK_STOCK_NETWORK, -1);
        g_free(label);
        g_free(esc);
        g_free(key);

        /* carpetas del servidor (de la caché; se actualizan al sincronizar) */
        for (j = 0; j < fl->len; j++) {
            SyncFolder  *f = fl->pdata[j];
            GtkTreeIter *parent = f->parent ? g_hash_table_lookup(iters, f->parent) : NULL;
            GtkTreeIter  child, *keep;
            char        *n = g_markup_escape_text(f->name, -1);
            char        *lbl = f->unread ? g_strdup_printf("<b>%s (%u)</b>", n, f->unread)
                                         : g_strdup(n);
            char        *fkey = g_strconcat(IMAP_PREFIX, a->id, "\n", f->raw, NULL);
            const char  *icon = !g_ascii_strcasecmp(f->raw, "INBOX") ? GTK_STOCK_HOME
                              : (f->special && !strcmp(f->special, "\\Trash")) ? GTK_STOCK_DELETE
                              : (f->special && !strcmp(f->special, "\\Sent")) ? GTK_STOCK_GO_FORWARD
                              : (f->special && !strcmp(f->special, "\\Drafts")) ? GTK_STOCK_EDIT
                              : GTK_STOCK_DIRECTORY;

            gtk_tree_store_append(mw->folders, &child, parent ? parent : &it);
            gtk_tree_store_set(mw->folders, &child, F_NAME, lbl, F_PATH, fkey,
                               F_ICON, icon, -1);
            keep = g_new(GtkTreeIter, 1);
            *keep = child;
            g_hash_table_insert(iters, f->raw, keep);
            g_free(n); g_free(lbl); g_free(fkey);
        }
        g_hash_table_destroy(iters);
        g_ptr_array_free(fl, TRUE);
    }
}

/* Busca la fila del árbol con esa clave y la selecciona sin recargar */
static gboolean
select_key_cb(GtkTreeModel *m, GtkTreePath *p, GtkTreeIter *it, gpointer data)
{
    MainWin *mw = data;
    char    *k;
    gboolean hit;

    gtk_tree_model_get(m, it, F_PATH, &k, -1);
    hit = g_strcmp0(k, mw->current_key) == 0;
    g_free(k);
    if (hit)
        gtk_tree_selection_select_iter(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->folder_view)), it);
    return hit;
}

static void
reselect_current(MainWin *mw)
{
    if (mw->current_key)
        gtk_tree_model_foreach(GTK_TREE_MODEL(mw->folders), select_key_cb, mw);
}

void
mainwin_refresh_accounts(MainWin *mw)
{
    if (mw->root) {
        char *root = g_strdup(mw->root);
        mainwin_set_root(mw, root);
        g_free(root);
    } else {
        gtk_tree_store_clear(mw->folders);
        add_account_rows(mw);
        gtk_tree_view_expand_all(GTK_TREE_VIEW(mw->folder_view));
        reselect_current(mw);
    }
}

void
mainwin_set_root(MainWin *mw, const char *dir)
{
    GtkTreeIter it;
    GtkTreePath *p;
    char        *base;

    if (dir != mw->root) {
        g_free(mw->root);
        mw->root = g_strdup(dir);
    }
    gtk_tree_store_clear(mw->folders);
    add_account_rows(mw);

    base = g_path_get_basename(dir);
    {
        char *esc = g_markup_escape_text(base, -1);
        gtk_tree_store_append(mw->folders, &it, NULL);
        gtk_tree_store_set(mw->folders, &it, F_NAME, esc, F_PATH, dir,
                           F_ICON, GTK_STOCK_HARDDISK, -1);
        g_free(esc);
    }
    g_free(base);
    add_subfolders(mw, &it, dir, 0);

    gtk_tree_view_expand_all(GTK_TREE_VIEW(mw->folder_view));
    if (mw->current_key) {          /* se estaba mirando algo: mantenerlo */
        reselect_current(mw);
    } else {
        p = gtk_tree_model_get_path(GTK_TREE_MODEL(mw->folders), &it);
        gtk_tree_view_set_cursor(GTK_TREE_VIEW(mw->folder_view), p, NULL, FALSE);
        gtk_tree_path_free(p);
    }
}

/* ---------- lista de mensajes (carga incremental) ---------- */

static void
stop_loading(MainWin *mw)
{
    if (mw->load_id) {
        g_source_remove(mw->load_id);
        mw->load_id = 0;
    }
    if (mw->pending) {
        g_ptr_array_free(mw->pending, TRUE);
        mw->pending = NULL;
    }
}

/* ---------- importantes en carpetas locales ----------
 * Maildir: la letra F en el nombre del archivo (estándar, la entienden
 * otros programas). Otras carpetas (MH de Sylpheed, .eml sueltos): en
 * ~/.local/share/pelicanmail/importantes-locales. */

static char *
local_marks_path(void)
{
    return g_build_filename(g_get_user_data_dir(), "pelicanmail", "importantes-locales", NULL);
}

static gboolean
in_maildir_cur(const char *path)
{
    char    *dir = g_path_get_dirname(path);
    char    *base = g_path_get_basename(dir);
    gboolean r = !strcmp(base, "cur") || !strcmp(base, "new");
    g_free(dir);
    g_free(base);
    return r;
}

static gboolean
local_is_flagged(const char *path)
{
    static GKeyFile *kf;
    static gint64    loaded;
    const char      *f;

    if (in_maildir_cur(path)) {
        f = strstr(path, ":2,");
        return f && strchr(f + 3, 'F');
    }
    /* se relee como mucho una vez por segundo */
    if (!kf || g_get_monotonic_time() - loaded > G_USEC_PER_SEC) {
        char *p = local_marks_path();
        if (kf)
            g_key_file_free(kf);
        kf = g_key_file_new();
        g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL);
        loaded = g_get_monotonic_time();
        g_free(p);
    }
    return g_key_file_get_boolean(kf, "importantes", path, NULL);
}

/* Devuelve la ruta nueva (puede cambiar el nombre en Maildir) */
static char *
local_set_flagged(const char *path, gboolean on)
{
    if (in_maildir_cur(path)) {
        char       *dir = g_path_get_dirname(path);
        char       *base = g_path_get_basename(path);
        char       *colon = strstr(base, ":2,");
        GString    *nb = g_string_new(NULL);
        const char *c, *old = colon ? colon + 3 : "";
        char       *np;

        g_string_append_len(nb, base, colon ? colon - base : (gssize) strlen(base));
        g_string_append(nb, ":2,");
        for (c = "DFPRST"; *c; c++)
            if ((*c == 'F') ? on : strchr(old, *c) != NULL)
                g_string_append_c(nb, *c);
        np = g_build_filename(dir, nb->str, NULL);
        if (g_rename(path, np) != 0) {
            g_free(np);
            np = g_strdup(path);
        }
        g_string_free(nb, TRUE);
        g_free(base);
        g_free(dir);
        return np;
    } else {
        GKeyFile *kf = g_key_file_new();
        char     *p = local_marks_path(), *d = g_path_get_dirname(p), *data;
        g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
        if (on)
            g_key_file_set_boolean(kf, "importantes", path, TRUE);
        else
            g_key_file_remove_key(kf, "importantes", path, NULL);
        data = g_key_file_to_data(kf, NULL, NULL);
        g_mkdir_with_parents(d, 0700);
        g_file_set_contents(p, data, -1, NULL);
        g_free(data); g_free(d); g_free(p);
        g_key_file_free(kf);
        return g_strdup(path);
    }
}

static void
list_append_summary(MainWin *mw, MsgSummary *s)
{
    GtkTreeIter it;
    char       *datestr = NULL;
    char       *sizestr = g_format_size(s->size);
    const char *crypto_icon = NULL;

    if (s->date) {
        GDateTime *dt = g_date_time_new_from_unix_local(s->date);
        datestr = g_date_time_format(dt, "%Y-%m-%d %H:%M");
        g_date_time_unref(dt);
    }
    if (s->crypto == CRYPTO_ENCRYPTED || s->crypto == CRYPTO_INLINE_ENCRYPTED)
        crypto_icon = GTK_STOCK_DIALOG_AUTHENTICATION;
    else if (s->crypto != CRYPTO_NONE)
        crypto_icon = GTK_STOCK_EDIT;

    SyncEntry  *e = mw->entry_info ? g_hash_table_lookup(mw->entry_info, s->path) : NULL;
    gboolean    unread = e && !e->seen;
    gboolean    flagged = e ? e->flagged : local_is_flagged(s->path);

    addrbook_learn(s->from_name, s->from_email);   /* para autocompletar */

    gtk_list_store_append(mw->list, &it);
    gtk_list_store_set(mw->list, &it,
                       L_UID, e ? e->uid : 0, L_UNREAD, unread,
                       L_WEIGHT, unread ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL,
                       L_FLAGGED, flagged, L_BG, flagged ? FLAG_BG : NULL,
                       L_ATTACH, s->n_attach ? "mail-attachment" : NULL,
                       L_CRYPTO, crypto_icon,
                       L_FROM, s->from,
                       L_SUBJECT, s->subject,
                       L_DATESTR, datestr ? datestr : "",
                       L_DATE, s->date,
                       L_PATH, s->path,
                       L_SIZESTR, sizestr, L_SIZE, s->size,
                       L_NATT, (gint) s->n_attach, L_CRYPTOK, (gint) s->crypto, -1);
    g_free(sizestr);
    g_free(datestr);
}

/* ¿El texto (ya en minúsculas) aparece en 's'? */
static gboolean
has_text(const char *s, const char *needle)
{
    char    *f;
    gboolean r;
    if (!s || !*s)
        return FALSE;
    f = g_utf8_casefold(s, -1);
    r = strstr(f, needle) != NULL;
    g_free(f);
    return r;
}

/* Contenido de un mensaje local (texto del cuerpo, decodificado) */
static gboolean
body_has_text(const char *path, const char *needle)
{
    GMimeMessage *m = msg_load(path, NULL);
    char         *body;
    gboolean      r;
    if (!m)
        return FALSE;
    body = msg_body_text(m);
    r = has_text(body, needle);
    g_free(body);
    g_object_unref(m);
    return r;
}

static gboolean
filter_matches(MainWin *mw, MsgSummary *s)
{
    const char *t = mw->filter_text;
    guint       f = mw->filter_fields;

    if (!t)
        return TRUE;
    if ((f & FILTER_SUBJECT) && has_text(s->subject, t))
        return TRUE;
    if ((f & FILTER_FROM) && (has_text(s->from, t) || has_text(s->from_email, t)))
        return TRUE;
    if ((f & FILTER_TO) && has_text(s->to, t))
        return TRUE;
    if (f & FILTER_BODY) {
        if (mw->imap_acc) {
            /* en IMAP lo buscó el servidor: viene la lista de UIDs */
            SyncEntry *e = mw->entry_info ? g_hash_table_lookup(mw->entry_info, s->path) : NULL;
            if (e && mw->filter_uids &&
                g_hash_table_contains(mw->filter_uids, GUINT_TO_POINTER(e->uid)))
                return TRUE;
        } else if (body_has_text(s->path, t)) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean
load_batch(gpointer data)
{
    MainWin *mw = data;
    guint    n = 0;
    /* leer el contenido de cada archivo es más lento: tandas más chicas */
    guint    batch = (mw->filter_text && (mw->filter_fields & FILTER_BODY) && !mw->imap_acc)
                     ? LOAD_BATCH / 4 : LOAD_BATCH;

    while (mw->pending_pos < mw->pending->len && n < batch) {
        const char *path = g_ptr_array_index(mw->pending, mw->pending_pos++);
        MsgSummary *s = msg_summary_new(path);
        if (s) {
            mw->filter_total++;
            if (filter_matches(mw, s)) {
                list_append_summary(mw, s);
                mw->filter_shown++;
            }
            msg_summary_free(s);
        }
        n++;
    }
    if (mw->pending_pos < mw->pending->len) {
        if (mw->filter_text)
            set_status(mw, _("Filtering… %u of %u (%u match)"),
                       mw->pending_pos, mw->pending->len, mw->filter_shown);
        else
            set_status(mw, _("Reading messages… %u of %u"),
                       mw->pending_pos, mw->pending->len);
        return TRUE;
    }
    if (mw->filter_text) {
        set_status(mw, ngettext("%u of %u message matches the filter",
                                "%u of %u messages match the filter", mw->filter_total),
                   mw->filter_shown, mw->filter_total);
    } else if (!mw->imap_acc) {
        int n = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(mw->list), NULL);
        set_status(mw, ngettext("%d message", "%d messages", n), n);
    }
    mw->load_id = 0;
    if (mw->reselect_uid) {         /* volver a marcar el mensaje que se miraba */
        GtkTreeIter it;
        gboolean    valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(mw->list), &it);
        while (valid) {
            guint uid;
            gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_UID, &uid, -1);
            if (uid == mw->reselect_uid) {
                char *path;
                gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_PATH, &path, -1);
                g_free(mw->current_path);
                mw->current_path = path;   /* evita volver a cargar la vista */
                gtk_tree_selection_unselect_all(
                    gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)));
                gtk_tree_selection_select_iter(
                    gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)), &it);
                break;
            }
            valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(mw->list), &it);
        }
        if (!valid) {   /* el mensaje que se miraba ya no está (movido, borrado) */
            msgview_clear(mw->mv);
            g_clear_pointer(&mw->current_path, g_free);
        }
        mw->reselect_uid = 0;
    }
    g_ptr_array_free(mw->pending, TRUE);
    mw->pending = NULL;
    return FALSE;
}

static void
collect_files(GPtrArray *out, const char *dir)
{
    GDir       *d = g_dir_open(dir, 0, NULL);
    const char *e;

    if (!d)
        return;
    while ((e = g_dir_read_name(d))) {
        char *full;
        if (e[0] == '.')
            continue;
        full = g_build_filename(dir, e, NULL);
        if (g_file_test(full, G_FILE_TEST_IS_REGULAR))
            g_ptr_array_add(out, full);
        else
            g_free(full);
    }
    g_dir_close(d);
}

static void
start_loading(MainWin *mw, GPtrArray *files)
{
    mw->pending = files;
    mw->pending_pos = 0;
    mw->filter_shown = mw->filter_total = 0;
    if (files->len == 0) {
        if (!mw->imap_acc)
            set_status(mw, _("Empty folder"));
        g_ptr_array_free(files, TRUE);
        mw->pending = NULL;
        return;
    }
    mw->load_id = g_idle_add(load_batch, mw);
}

static void
load_folder(MainWin *mw, const char *dir)
{
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);

    stop_loading(mw);
    gtk_list_store_clear(mw->list);
    msgview_clear(mw->mv);
    g_free(mw->current_path);
    mw->current_path = NULL;
    g_clear_pointer(&mw->imap_acc, g_free);
    g_clear_pointer(&mw->imap_folder, g_free);
    g_clear_pointer(&mw->entry_info, g_hash_table_destroy);

    if (is_maildir(dir)) {
        char *cur = g_build_filename(dir, "cur", NULL);
        char *nw = g_build_filename(dir, "new", NULL);
        collect_files(files, nw);
        collect_files(files, cur);
        g_free(cur);
        g_free(nw);
    } else {
        collect_files(files, dir);
    }
    start_loading(mw, files);
}

void
mainwin_add_files(MainWin *mw, char **files)
{
    GPtrArray *arr = g_ptr_array_new_with_free_func(g_free);
    int        i;

    for (i = 0; files && files[i]; i++)
        g_ptr_array_add(arr, g_strdup(files[i]));
    stop_loading(mw);
    start_loading(mw, arr);
}

/* ---------- IMAP: cuentas en segundo plano ---------- */

static Account *
find_account(const char *id)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; i < arr->len; i++)
        if (!g_strcmp0(((Account *) arr->pdata[i])->id, id))
            return arr->pdata[i];
    return NULL;
}

static char *ask_password_for(MainWin *mw, Account *a, const char *why, const char *user,
                              const char *server, gboolean *remember);

/* Pide la contraseña. TRUE si la escribió; *remember si quiere guardarla */
static char *
ask_password(MainWin *mw, Account *a, const char *why, gboolean *remember)
{
    return ask_password_for(mw, a, why, a->in_user, a->in_server, remember);
}

static char *
ask_password_for(MainWin *mw, Account *a, const char *why, const char *user,
                 const char *server, gboolean *remember)
{
    GtkWidget *d, *area, *e, *chk, *l;
    char      *msg, *pw = NULL;

    d = gtk_dialog_new_with_buttons(_("Password"), GTK_WINDOW(mw->window), GTK_DIALOG_MODAL,
                                    GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                    GTK_STOCK_OK, GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(area), 10);
    gtk_box_set_spacing(GTK_BOX(area), 8);
    msg = g_markup_printf_escaped(_("%s%s<b>Password for %s</b> (%s on %s):"),
                                  why ? why : "", why ? "\n\n" : "",
                                  a->email, user, server);
    l = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(l), msg);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_misc_set_alignment(GTK_MISC(l), 0, 0.5);
    g_free(msg);
    gtk_box_pack_start(GTK_BOX(area), l, FALSE, FALSE, 0);
    e = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(e), FALSE);
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_box_pack_start(GTK_BOX(area), e, FALSE, FALSE, 0);
    chk = gtk_check_button_new_with_mnemonic(_("_Remember the password"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), a->remember_password);
    gtk_box_pack_start(GTK_BOX(area), chk, FALSE, FALSE, 0);
    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK && *gtk_entry_get_text(GTK_ENTRY(e))) {
        pw = g_strdup(gtk_entry_get_text(GTK_ENTRY(e)));
        *remember = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk));
    }
    gtk_widget_destroy(d);
    return pw;
}

static void
use_password(MainWin *mw, Account *a, const char *pw, gboolean remember)
{
    g_hash_table_insert(mw->session_pw, g_strdup(a->id), g_strdup(pw));
    if (remember) {
        g_free(a->in_password);
        a->in_password = g_strdup(pw);
        a->remember_password = TRUE;
        accounts_save(NULL);
    }
}

static const char *
password_for(MainWin *mw, Account *a)
{
    const char *pw = g_hash_table_lookup(mw->session_pw, a->id);
    if (pw)
        return pw;
    if (a->remember_password && a->in_password && *a->in_password)
        return a->in_password;
    return NULL;
}

/* Contraseña para enviar (la pide la ventana de redacción) */
static char *
compose_password(Account *a, gboolean smtp, const char *why, gpointer data)
{
    MainWin   *mw = data;
    gboolean   remember = FALSE;
    char      *pw;

    if (smtp && !a->smtp_same_login) {
        if (!why && a->smtp_password && *a->smtp_password)
            return g_strdup(a->smtp_password);
        pw = ask_password_for(mw, a, why, a->smtp_user, a->smtp_server, &remember);
        if (pw && remember) {
            g_free(a->smtp_password);
            a->smtp_password = g_strdup(pw);
            a->remember_password = TRUE;
            accounts_save(NULL);
        }
        return pw;
    }
    if (!why) {
        const char *p = password_for(mw, a);
        if (p)
            return g_strdup(p);
    }
    pw = ask_password(mw, a, why, &remember);
    if (pw)
        use_password(mw, a, pw, remember);
    return pw;
}

/* Arranca el hilo de la cuenta; si falta la contraseña la pide
 * (interactive) o no hace nada */
static gboolean
ensure_started(MainWin *mw, Account *a, gboolean interactive)
{
    const char *pw;

    if (a->in_proto != PROTO_IMAP || !a->enabled || mw->offline)
        return FALSE;
    if (mailsync_running(a->id))
        return TRUE;
    pw = password_for(mw, a);
    if (!pw && interactive) {
        gboolean remember = FALSE;
        char    *typed = ask_password(mw, a, NULL, &remember);
        if (typed) {
            use_password(mw, a, typed, remember);
            memset(typed, 0, strlen(typed));
            g_free(typed);
            pw = password_for(mw, a);
        }
    }
    if (!pw)
        return FALSE;
    mailsync_start(a, pw);
    return TRUE;
}

static void
load_imap_list(MainWin *mw, guint32 keep_uid)
{
    GPtrArray *entries, *paths;
    guint      i;

    stop_loading(mw);
    gtk_list_store_clear(mw->list);
    if (mw->entry_info)
        g_hash_table_destroy(mw->entry_info);
    mw->entry_info = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, NULL);
    entries = mailsync_cached_entries(mw->imap_acc, mw->imap_folder);
    paths = g_ptr_array_new_with_free_func(g_free);
    for (i = 0; i < entries->len; i++) {
        SyncEntry *e = entries->pdata[i];
        g_hash_table_insert(mw->entry_info, e->path, e);
        g_ptr_array_add(paths, g_strdup(e->path));
    }
    /* las entradas viven lo que vive la tabla */
    g_object_set_data_full(G_OBJECT(mw->list), "entries", entries,
                           (GDestroyNotify) g_ptr_array_unref);
    mw->reselect_uid = keep_uid;
    start_loading(mw, paths);
}

static void
open_imap_folder(MainWin *mw, const char *acc, const char *folder)
{
    Account *a = find_account(acc);

    msgview_clear(mw->mv);
    g_free(mw->current_path);
    mw->current_path = NULL;
    g_free(mw->imap_acc);
    g_free(mw->imap_folder);
    mw->imap_acc = g_strdup(acc);
    mw->imap_folder = g_strdup(folder);
    mw->pending_uid = 0;
    load_imap_list(mw, 0);   /* lo que haya en la caché, al instante */
    if (a && ensure_started(mw, a, TRUE)) {
        char *nice = g_ascii_strcasecmp(folder, "INBOX") ? imap_mutf7_to_utf8(folder)
                                                         : g_strdup(_("Inbox"));
        set_status(mw, _("Updating %s…"), nice);
        g_free(nice);
        mailsync_sync_folder(acc, folder);
    } else {
        set_status(mw, _("Offline: showing the local copy"));
    }
}

/* Ruta del mensaje de una fila. En IMAP, al cambiar las marcas (leído,
 * importante) el archivo de la caché cambia de nombre: si la ruta guardada
 * ya no existe, se busca por UID y se actualiza la fila. */
static char *
row_path(MainWin *mw, GtkTreeIter *it)
{
    char *path = NULL;
    guint uid = 0;

    gtk_tree_model_get(GTK_TREE_MODEL(mw->list), it, L_PATH, &path, L_UID, &uid, -1);
    if (!path || g_file_test(path, G_FILE_TEST_EXISTS) || !mw->imap_acc || !uid)
        return path;
    {
        char       *dir = mailsync_cache_dir(mw->imap_acc, mw->imap_folder);
        const char *subs[] = { "cur", ".encabezados" };
        char        prefix[24], exact[16];
        guint       i;
        g_snprintf(prefix, sizeof prefix, "%u:", uid);
        g_snprintf(exact, sizeof exact, "%u", uid);
        for (i = 0; i < G_N_ELEMENTS(subs); i++) {
            char       *d = g_build_filename(dir, subs[i], NULL);
            GDir       *gd = g_dir_open(d, 0, NULL);
            const char *e;
            char       *found = NULL;
            while (gd && (e = g_dir_read_name(gd)) && !found)
                if (g_str_has_prefix(e, prefix) || !strcmp(e, exact))
                    found = g_build_filename(d, e, NULL);
            if (gd)
                g_dir_close(gd);
            g_free(d);
            if (found) {
                if (mw->entry_info) {
                    SyncEntry *se = g_hash_table_lookup(mw->entry_info, path);
                    if (se) {   /* la tabla usa e->path como clave */
                        g_hash_table_steal(mw->entry_info, path);
                        g_free(se->path);
                        se->path = g_strdup(found);
                        g_hash_table_insert(mw->entry_info, se->path, se);
                    }
                }
                if (!g_strcmp0(mw->current_path, path)) {
                    g_free(mw->current_path);
                    mw->current_path = g_strdup(found);
                }
                gtk_list_store_set(mw->list, it, L_PATH, found, -1);
                g_free(path);
                path = found;
                break;
            }
        }
        g_free(dir);
    }
    return path;
}

/* Primera fila seleccionada (la lista admite selección múltiple) */
static gboolean
first_selected(MainWin *mw, GtkTreeIter *it)
{
    GtkTreeModel *m;
    GList        *rows = gtk_tree_selection_get_selected_rows(
                             gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)), &m);
    gboolean      ok = rows && gtk_tree_model_get_iter(m, it, rows->data);
    g_list_free_full(rows, (GDestroyNotify) gtk_tree_path_free);
    return ok;
}

static int
n_selected(MainWin *mw)
{
    return gtk_tree_selection_count_selected_rows(
               gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)));
}

static guint32
selected_uid(MainWin *mw)
{
    GtkTreeIter it;
    guint       uid = 0;
    if (n_selected(mw) == 1 && first_selected(mw, &it))
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_UID, &uid, -1);
    return uid;
}

/* Al abrir un mensaje IMAP: bajarlo si solo hay encabezados y marcarlo leído */
static void
imap_message_opened(MainWin *mw, GtkTreeIter *it)
{
    guint    uid;
    gboolean unread;
    char    *path;

    gtk_tree_model_get(GTK_TREE_MODEL(mw->list), it, L_UID, &uid, L_UNREAD, &unread,
                       L_PATH, &path, -1);
    if (path && strstr(path, G_DIR_SEPARATOR_S ".encabezados" G_DIR_SEPARATOR_S)) {
        mw->pending_uid = uid;
        set_status(mw, _("Downloading the message…"));
        mailsync_fetch_body(mw->imap_acc, mw->imap_folder, uid);
    }
    if (unread) {
        gtk_list_store_set(mw->list, it, L_UNREAD, FALSE, L_WEIGHT, PANGO_WEIGHT_NORMAL, -1);
        mailsync_set_seen(mw->imap_acc, mw->imap_folder, uid, TRUE);
    }
    g_free(path);
}

static void
cert_dialog(MainWin *mw, Account *a, const SyncEvent *ev)
{
    GtkWidget *d;
    char      *fp = g_ascii_strup(ev->cert_fpr, -1);
    GString   *pretty = g_string_new(NULL);
    gint       r;
    guint      i;

    for (i = 0; fp[i]; i += 2) {   /* AB:CD:EF... más fácil de comparar */
        if (i) g_string_append_c(pretty, i % 32 ? ':' : '\n');
        g_string_append_len(pretty, fp + i, 2);
    }
    d = gtk_message_dialog_new(GTK_WINDOW(mw->window), GTK_DIALOG_MODAL,
                               GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
                               _("The certificate of %s is not trusted"), a->in_server);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        _("%s\nSHA-256 fingerprint:\n%s\n\nIf someone intercepted the "
          "connection, they could read your password and your mail. Only "
          "trust it if you know the server uses this certificate (for "
          "example, a self-signed one from your provider or your "
          "institution) and you compared the fingerprint."), ev->cert_info ? ev->cert_info : "", pretty->str);
    gtk_dialog_add_buttons(GTK_DIALOG(d), GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                           _("_Trust this certificate"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    g_string_free(pretty, TRUE);
    g_free(fp);
    if (r == GTK_RESPONSE_ACCEPT) {
        g_free(a->tls_fpr);
        a->tls_fpr = g_strdup(ev->cert_fpr);
        accounts_save(NULL);
        mailsync_start(a, password_for(mw, a));
        mailsync_sync_folders(a->id);
        mailsync_sync_folder(a->id, "INBOX");
        if (mw->imap_acc && !strcmp(mw->imap_acc, a->id) &&
            g_ascii_strcasecmp(mw->imap_folder, "INBOX"))
            mailsync_sync_folder(a->id, mw->imap_folder);
    } else {
        set_status(mw, _("%s: connection cancelled (untrusted certificate)"), a->email);
    }
}

static void
on_sync_event(const SyncEvent *ev, gpointer data)
{
    MainWin *mw = data;
    Account *a = find_account(ev->account);
    gboolean current = mw->imap_acc && !g_strcmp0(mw->imap_acc, ev->account);

    if (!a)
        return;
    switch (ev->type) {
    case SYNC_EV_FOLDERS:
        mainwin_refresh_accounts(mw);
        break;
    case SYNC_EV_FOLDER:
        if (current && !g_strcmp0(mw->imap_folder, ev->folder) && !mw->load_id)
            load_imap_list(mw, selected_uid(mw));
        break;
    case SYNC_EV_BODY:
        if (current && !g_strcmp0(mw->imap_folder, ev->folder)) {
            /* actualizar la fila y, si sigue seleccionada, mostrarla */
            GtkTreeIter it;
            gboolean    valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(mw->list), &it);
            while (valid) {
                guint uid;
                gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_UID, &uid, -1);
                if (uid == ev->uid) {
                    gtk_list_store_set(mw->list, &it, L_PATH, ev->path, -1);
                    break;
                }
                valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(mw->list), &it);
            }
            if (mw->pending_uid == ev->uid && mw->pending_compose) {
                compose_open(GTK_WINDOW(mw->window), mw->pending_compose, ev->path,
                             mw->imap_acc, mw->imap_folder, ev->uid);
                mw->pending_compose = COMPOSE_NONE;
                mw->pending_uid = 0;
                set_status(mw, _("Message downloaded"));
            } else if (mw->pending_uid == ev->uid && selected_uid(mw) == ev->uid) {
                GError *err = NULL;
                if (!msgview_show_file(mw->mv, ev->path, &err)) {
                    set_status(mw, _("Error: %s"), err->message);
                    g_clear_error(&err);
                } else {
                    set_status(mw, _("Message downloaded"));
                }
                g_free(mw->current_path);
                mw->current_path = g_strdup(ev->path);
                mw->pending_uid = 0;
            }
        }
        break;
    case SYNC_EV_STATUS:
    case SYNC_EV_CONNECTED:
        set_status(mw, "%s: %s", a->name,
                   ev->type == SYNC_EV_CONNECTED ? "conectado" : ev->text);
        break;
    case SYNC_EV_ERROR:
        set_status(mw, "%s: %s", a->name, ev->text);
        break;
    case SYNC_EV_AUTH_ERROR:
        if (!mw->dialog_open) {
            gboolean remember = FALSE;
            char    *why = g_strdup_printf(_("The server rejected the login:\n%s"),
                                           ev->text);
            char    *pw;
            mw->dialog_open = TRUE;
            pw = ask_password(mw, a, why, &remember);
            mw->dialog_open = FALSE;
            g_free(why);
            if (pw) {
                use_password(mw, a, pw, remember);
                mailsync_start(a, pw);
                mailsync_sync_folders(a->id);
                mailsync_sync_folder(a->id, "INBOX");
                if (current && g_ascii_strcasecmp(mw->imap_folder, "INBOX"))
                    mailsync_sync_folder(a->id, mw->imap_folder);
                memset(pw, 0, strlen(pw));
                g_free(pw);
            } else {
                set_status(mw, _("%s: offline (password rejected)"), a->email);
            }
        }
        break;
    case SYNC_EV_SEARCH:
        if (mw->filter_waiting && !g_strcmp0(ev->account, mw->imap_acc) &&
            !g_strcmp0(ev->folder, mw->imap_folder) && !g_strcmp0(ev->text, mw->filter_raw)) {
            char **u = g_strsplit(ev->path ? ev->path : "", ",", -1);
            int    k;
            mw->filter_uids = g_hash_table_new(g_direct_hash, g_direct_equal);
            for (k = 0; u[k]; k++)
                if (*u[k])
                    g_hash_table_add(mw->filter_uids,
                                     GUINT_TO_POINTER((guint) strtoul(u[k], NULL, 10)));
            g_strfreev(u);
            mw->filter_waiting = FALSE;
            load_imap_list(mw, selected_uid(mw));
        }
        break;
    case SYNC_EV_SECURITY:
        a->in_security = (AccountSecurity) ev->uid;
        accounts_save(NULL);
        set_status(mw, _("%s: port %d uses STARTTLS; fix the account "
                         "settings (it is still an encrypted connection)"), a->name, a->in_port);
        break;
    case SYNC_EV_CERT_ERROR:
        if (!mw->dialog_open) {
            mw->dialog_open = TRUE;
            cert_dialog(mw, a, ev);
            mw->dialog_open = FALSE;
        }
        break;
    }
}

/* Revisión periódica: carpetas (contadores), Entrada y la carpeta abierta */
static gboolean
on_poll(gpointer data)
{
    MainWin   *mw = data;
    GPtrArray *arr = accounts_get();
    guint      i;

    if (mw->offline)
        return TRUE;
    for (i = 0; i < arr->len; i++) {
        Account *a = arr->pdata[i];
        if (!mailsync_running(a->id))
            continue;
        mailsync_sync_folders(a->id);
        mailsync_sync_folder(a->id, "INBOX");
        if (mw->imap_acc && !strcmp(mw->imap_acc, a->id) &&
            g_ascii_strcasecmp(mw->imap_folder, "INBOX"))
            mailsync_sync_folder(a->id, mw->imap_folder);
    }
    return TRUE;
}

/* Al iniciar: conectar las cuentas IMAP que tienen contraseña guardada */
void
mainwin_start_sync(MainWin *mw)
{
    GPtrArray *arr = accounts_get();
    guint      i;

    for (i = 0; i < arr->len; i++) {
        Account *a = arr->pdata[i];
        if (ensure_started(mw, a, FALSE)) {
            mailsync_sync_folders(a->id);
            mailsync_sync_folder(a->id, "INBOX");
        }
    }
    if (!mw->poll_id)
        mw->poll_id = g_timeout_add_seconds(POLL_SECONDS, on_poll, mw);
}

/* ---------- señales ---------- */

static void
on_folder_changed(GtkTreeSelection *sel, MainWin *mw)
{
    filter_reset(mw);
    GtkTreeModel *model;
    GtkTreeIter   it;
    char         *path;

    if (!gtk_tree_selection_get_selected(sel, &model, &it))
        return;
    gtk_tree_model_get(model, &it, F_PATH, &path, -1);
    if (g_strcmp0(path, mw->current_key) == 0) {   /* ya se está mostrando */
        g_free(path);
        return;
    }
    g_free(mw->current_key);
    mw->current_key = g_strdup(path);

    if (g_str_has_prefix(path, ACCOUNT_PREFIX)) {
        Account *a = find_account(path + strlen(ACCOUNT_PREFIX));
        stop_loading(mw);
        gtk_list_store_clear(mw->list);
        msgview_clear(mw->mv);
        g_free(mw->current_path);
        mw->current_path = NULL;
        g_clear_pointer(&mw->imap_acc, g_free);
        g_clear_pointer(&mw->imap_folder, g_free);
        if (a && a->in_proto == PROTO_POP3) {
            set_status(mw, _("%s — POP3 is not supported yet; it comes in an upcoming stage."), a->email);
        } else if (a && ensure_started(mw, a, TRUE)) {
            set_status(mw, _("%s — looking for folders on %s…"), a->email, a->in_server);
            mailsync_sync_folders(a->id);
        }
    } else if (g_str_has_prefix(path, IMAP_PREFIX)) {
        char *nl = strchr(path, '\n');
        if (nl) {
            *nl = '\0';
            open_imap_folder(mw, path + strlen(IMAP_PREFIX), nl + 1);
        }
    } else {
        load_folder(mw, path);
    }
    g_free(path);
}

static void
on_folder_activated(GtkTreeView *tv, GtkTreePath *p, GtkTreeViewColumn *c, MainWin *mw)
{
    if (gtk_tree_view_row_expanded(tv, p))
        gtk_tree_view_collapse_row(tv, p);
    else
        gtk_tree_view_expand_row(tv, p, FALSE);
}

static void
accounts_changed_cb(gpointer data)
{
    MainWin   *mw = data;
    GPtrArray *arr = accounts_get();
    guint      i;

    /* cuentas editadas: el hilo toma los datos nuevos */
    for (i = 0; i < arr->len; i++) {
        Account *a = arr->pdata[i];
        if (mailsync_running(a->id)) {
            const char *pw = password_for(mw, a);
            if (a->in_proto != PROTO_IMAP || !a->enabled)
                mailsync_stop(a->id);
            else if (pw)
                mailsync_start(a, pw);
        }
    }
    /* cuentas borradas: cortar su hilo */
    {
        GList *ids = g_hash_table_get_keys(mw->session_pw), *l;
        for (l = ids; l; l = l->next)
            if (!find_account(l->data))
                mailsync_stop(l->data);
        g_list_free(ids);
    }
    mainwin_refresh_accounts(mw);
    mainwin_start_sync(mw);   /* las recién habilitadas */
}

static void
on_accounts(GtkWidget *w, MainWin *mw)
{
    accounts_dialog_run(GTK_WINDOW(mw->window), accounts_changed_cb, mw);
}

static void
on_new_account(GtkWidget *w, MainWin *mw)
{
    Account *a = account_wizard_run(GTK_WINDOW(mw->window));
    if (a) {
        mainwin_refresh_accounts(mw);
        if (ensure_started(mw, a, TRUE)) {
            mailsync_sync_folders(a->id);
            mailsync_sync_folder(a->id, "INBOX");
        }
    }
}

static void
on_message_changed(GtkTreeSelection *sel, MainWin *mw)
{
    GtkTreeIter   it;
    char         *path;
    GError       *err = NULL;

    if (gtk_tree_selection_count_selected_rows(sel) != 1) {
        int n = gtk_tree_selection_count_selected_rows(sel);
        if (n > 1)
            set_status(mw, ngettext("%d message selected", "%d messages selected", n), n);
        return;
    }
    if (!first_selected(mw, &it))
        return;
    path = row_path(mw, &it);
    if (!mw->show_preview) {      /* sin vista previa no se carga nada */
        g_free(path);
        return;
    }
    if (g_strcmp0(path, mw->current_path) != 0) {
        if (!msgview_show_file(mw->mv, path, &err)) {
            set_status(mw, _("Error: %s"), err->message);
            g_clear_error(&err);
        }
        g_free(mw->current_path);
        mw->current_path = path;
        if (mw->imap_acc)
            imap_message_opened(mw, &it);
    } else {
        g_free(path);
    }
}

static void
on_open_folder(GtkWidget *w, MainWin *mw)
{
    GtkWidget *dlg = gtk_file_chooser_dialog_new(_("Open Mail Folder"),
        GTK_WINDOW(mw->window), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
        GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
        GTK_STOCK_OPEN, GTK_RESPONSE_ACCEPT, NULL);

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *dir = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        mainwin_set_root(mw, dir);
        g_free(dir);
    }
    gtk_widget_destroy(dlg);
}

static void
on_open_message(GtkWidget *w, MainWin *mw)
{
    GtkWidget     *dlg = gtk_file_chooser_dialog_new(_("Open Message"),
        GTK_WINDOW(mw->window), GTK_FILE_CHOOSER_ACTION_OPEN,
        GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
        GTK_STOCK_OPEN, GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter *f = gtk_file_filter_new();

    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_filter_set_name(f, _("Email messages (*.eml)"));
    gtk_file_filter_add_pattern(f, "*.eml");
    gtk_file_filter_add_mime_type(f, "message/rfc822");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), f);
    f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, _("All files"));
    gtk_file_filter_add_pattern(f, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), f);

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        GSList *names = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(dlg));
        GSList *l;
        GPtrArray *arr = g_ptr_array_new();
        for (l = names; l; l = l->next)
            g_ptr_array_add(arr, l->data);
        g_ptr_array_add(arr, NULL);
        gtk_tree_selection_unselect_all(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->folder_view)));
        gtk_list_store_clear(mw->list);
        mainwin_add_files(mw, (char **) arr->pdata);
        g_ptr_array_free(arr, TRUE);
        g_slist_free_full(names, g_free);
    }
    gtk_widget_destroy(dlg);
}

static void
on_reload(GtkWidget *w, MainWin *mw)
{
    on_folder_changed(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->folder_view)), mw);
}

static void
on_about(GtkWidget *w, MainWin *mw)
{
    /* toda la información en el recuadro principal, igual en los cinco
     * programas: sin botones de créditos ni de licencia */
    char *info = g_strdup_printf("%s\n%s", "Copyright © 2026 Santiago Roland Alvarez (@asterismo)",
                                 _("License: GNU GPL version 3 or later"));
    /* el logo grande (el animal con su objeto), no el ícono de la ventana */
    GdkPixbuf *logo = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), "pelicanmail-logo",
                                               128, 0, NULL);
    gtk_show_about_dialog(GTK_WINDOW(mw->window),
        "program-name", "PelicanMail",
        "version", PELICANMAIL_VERSION,
        "logo", logo,
        "comments", _("Lightweight GTK2 email client"),
        "copyright", info,
        "website", "https://github.com/asterismo",
        "website-label", "github.com/asterismo",
        NULL);
    if (logo)
        g_object_unref(logo);
    g_free(info);
}

static void save_split(MainWin *mw);

static void
on_quit(GtkWidget *w, MainWin *mw)
{
    save_split(mw);
    stop_loading(mw);
    if (mw->poll_id)
        g_source_remove(mw->poll_id);
    mw->poll_id = 0;
    mailsync_shutdown();
    addrbook_flush();
    gtk_main_quit();
}

/* ---------- orden de la lista (se recuerda entre sesiones) ---------- */

static char *
config_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "pelicanmail", "pelicanmail.conf", NULL);
}

static gint
sort_collate(GtkTreeModel *model, GtkTreeIter *a, GtkTreeIter *b, gpointer col)
{
    char *sa, *sb;
    gint  r;

    gtk_tree_model_get(model, a, GPOINTER_TO_INT(col), &sa, -1);
    gtk_tree_model_get(model, b, GPOINTER_TO_INT(col), &sb, -1);
    /* "Re: " y "Fwd: " no cuentan al ordenar por asunto */
    r = g_utf8_collate(sa ? sa : "", sb ? sb : "");
    if (GPOINTER_TO_INT(col) == L_SUBJECT && sa && sb) {
        const char *pa = sa, *pb = sb;
        while (!g_ascii_strncasecmp(pa, "re: ", 4) || !g_ascii_strncasecmp(pa, "fw: ", 4)) pa += 4;
        while (!g_ascii_strncasecmp(pb, "re: ", 4) || !g_ascii_strncasecmp(pb, "fw: ", 4)) pb += 4;
        while (!g_ascii_strncasecmp(pa, "fwd: ", 5)) pa += 5;
        while (!g_ascii_strncasecmp(pb, "fwd: ", 5)) pb += 5;
        r = g_utf8_collate(pa, pb);
    }
    g_free(sa);
    g_free(sb);
    return r;
}

static void
load_sort(MainWin *mw)
{
    GKeyFile *kf = g_key_file_new();
    char     *path = config_path();
    gint      col = L_DATE, order = GTK_SORT_DESCENDING;

    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        GError *e = NULL;
        gint c = g_key_file_get_integer(kf, "lista", "columna", &e);
        if (!e && c >= 0 && c < L_N) col = c;
        g_clear_error(&e);
        c = g_key_file_get_integer(kf, "lista", "descendente", &e);
        if (!e) order = c ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING;
        g_clear_error(&e);
    }
    gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(mw->list), col, order);
    g_key_file_free(kf);
    g_free(path);
}

static void
on_sort_changed(GtkTreeSortable *s, MainWin *mw)
{
    GKeyFile   *kf = g_key_file_new();
    char       *path = config_path();
    char       *dir = g_path_get_dirname(path);
    char       *data;
    gint        col;
    GtkSortType order;

    if (!gtk_tree_sortable_get_sort_column_id(s, &col, &order))
        goto out;
    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(kf, "lista", "columna", col);
    g_key_file_set_integer(kf, "lista", "descendente", order == GTK_SORT_DESCENDING);
    data = g_key_file_to_data(kf, NULL, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(path, data, -1, NULL);
    g_free(data);
out:
    g_key_file_free(kf);
    g_free(dir);
    g_free(path);
}

/* ---------- preferencias simples en pelicanmail.conf ---------- */

static int
conf_get_int(const char *group, const char *key, int def)
{
    GKeyFile *kf = g_key_file_new();
    char     *path = config_path();
    GError   *e = NULL;
    int       v = def;

    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        v = g_key_file_get_integer(kf, group, key, &e);
        if (e) { v = def; g_error_free(e); }
    }
    g_key_file_free(kf);
    g_free(path);
    return v;
}

static void
conf_set_int(const char *group, const char *key, int v)
{
    GKeyFile *kf = g_key_file_new();
    char     *path = config_path(), *dir = g_path_get_dirname(path), *data;

    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(kf, group, key, v);
    data = g_key_file_to_data(kf, NULL, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(path, data, -1, NULL);
    g_free(data);
    g_free(dir);
    g_free(path);
    g_key_file_free(kf);
}

/* ---------- diseño: clásico o 3 columnas, vista previa visible o no ---------- */

static void
apply_layout(MainWin *mw)
{
    GtkWidget *inner;

    g_object_ref(mw->list_box);
    g_object_ref(mw->preview);
    if (mw->inner) {
        gtk_container_remove(GTK_CONTAINER(mw->inner), mw->list_box);
        gtk_container_remove(GTK_CONTAINER(mw->inner), mw->preview);
        gtk_widget_destroy(mw->inner);
    }

    if (mw->layout == LAYOUT_COLUMNS) {
        /* carpetas | lista | mensaje */
        inner = gtk_hpaned_new();
        gtk_paned_pack1(GTK_PANED(inner), mw->list_box, TRUE, FALSE);
        gtk_paned_pack2(GTK_PANED(inner), mw->preview, TRUE, FALSE);
        gtk_paned_set_position(GTK_PANED(inner),
            conf_get_int("diseno", "columnas_lista", 420));
    } else {
        /* carpetas | lista arriba, mensaje abajo */
        inner = gtk_vpaned_new();
        gtk_paned_pack1(GTK_PANED(inner), mw->list_box, FALSE, FALSE);
        gtk_paned_pack2(GTK_PANED(inner), mw->preview, TRUE, FALSE);
        gtk_paned_set_position(GTK_PANED(inner),
            conf_get_int("diseno", "clasico_lista", 250));
    }
    mw->inner = inner;
    {
        /* en 3 columnas la lista es angosta: filas de dos líneas */
        gboolean compact = mw->layout == LAYOUT_COLUMNS && mw->show_preview;
        int i;
        for (i = 0; i < 4; i++)
            gtk_tree_view_column_set_visible(mw->col_wide[i], !compact);
        gtk_tree_view_column_set_visible(mw->col_compact, compact);
    }
    gtk_paned_pack2(GTK_PANED(mw->hpaned), inner, TRUE, FALSE);
    gtk_widget_show(inner);
    gtk_widget_show_all(mw->list_box);
    gtk_widget_set_visible(mw->preview, mw->show_preview);

    g_object_unref(mw->list_box);
    g_object_unref(mw->preview);
}

/* Guarda la posición del divisor del diseño actual */
static void
save_split(MainWin *mw)
{
    if (mw->inner && mw->show_preview)
        conf_set_int("diseno",
                     mw->layout == LAYOUT_COLUMNS ? "columnas_lista" : "clasico_lista",
                     gtk_paned_get_position(GTK_PANED(mw->inner)));
}

static void
on_toggle_preview(GtkCheckMenuItem *item, MainWin *mw)
{
    if (mw->syncing_menu)
        return;
    save_split(mw);
    mw->show_preview = gtk_check_menu_item_get_active(item);
    conf_set_int("diseno", "vista_previa", mw->show_preview);
    apply_layout(mw);   /* sin vista previa la lista usa todas las columnas */
    if (mw->show_preview) {
        /* mostrar el mensaje seleccionado, si hay */
        g_free(mw->current_path);
        mw->current_path = NULL;
        g_signal_emit_by_name(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                              "changed");
    } else {
        msgview_clear(mw->mv);
        g_free(mw->current_path);
        mw->current_path = NULL;
    }
}

static void
on_toggle_thumbs(GtkCheckMenuItem *item, MainWin *mw)
{
    if (mw->syncing_menu)
        return;
    mw->show_thumbs = gtk_check_menu_item_get_active(item);
    conf_set_int("diseno", "miniaturas", mw->show_thumbs);
    msgview_set_thumbnails(mw->mv, mw->show_thumbs);
}

static void
on_layout(GtkRadioMenuItem *item, MainWin *mw)
{
    int layout = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "layout"));

    if (mw->syncing_menu || !gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(item)) ||
        layout == mw->layout)
        return;
    save_split(mw);
    mw->layout = layout;
    conf_set_int("diseno", "disposicion", layout);
    apply_layout(mw);
}

/* ---------- ventana de un mensaje (doble clic) ---------- */

typedef struct {
    MainWin   *mw;
    GtkWidget *win;
    char      *path, *acc, *folder;
    guint32    uid;
} MsgWin;

static void
msgwin_free(MsgWin *w)
{
    g_free(w->path); g_free(w->acc); g_free(w->folder);
    g_free(w);
}

static void
msgwin_compose(MsgWin *w, ComposeMode mode)
{
    compose_open(GTK_WINDOW(w->mw->window), mode, w->path, w->acc, w->folder, w->uid);
}

static void on_mw_reply(GtkWidget *b, MsgWin *w)     { msgwin_compose(w, COMPOSE_REPLY); }
static void on_mw_reply_all(GtkWidget *b, MsgWin *w) { msgwin_compose(w, COMPOSE_REPLY_ALL); }
static void on_mw_forward(GtkWidget *b, MsgWin *w)   { msgwin_compose(w, COMPOSE_FORWARD); }

static void
on_mw_delete(GtkWidget *b, MsgWin *w)
{
    MainWin    *mw = w->mw;
    GtkTreeIter it;
    gboolean    valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(mw->list), &it);

    /* la fila de este mensaje en la lista (si sigue ahí) */
    while (valid) {
        char *p;
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_PATH, &p, -1);
        if (!g_strcmp0(p, w->path)) {
            GtkTreePath *tp = gtk_tree_model_get_path(GTK_TREE_MODEL(mw->list), &it);
            GList       *one = g_list_append(NULL, gtk_tree_row_reference_new(
                                                 GTK_TREE_MODEL(mw->list), tp));
            gtk_tree_path_free(tp);
            g_free(p);
            delete_refs(mw, one);
            refs_free(one);
            gtk_widget_destroy(w->win);
            return;
        }
        g_free(p);
        valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(mw->list), &it);
    }
}

static GtkWidget *
msgwin_toolbar(MsgWin *w)
{
    GtkWidget *tb = gtk_toolbar_new();
    tool_button(tb, "mail-reply-sender", GTK_STOCK_UNDO, _("Reply"), NULL,
                G_CALLBACK(on_mw_reply), (MainWin *) w);
    tool_button(tb, "mail-reply-all", GTK_STOCK_UNDO, _("Reply All"), NULL,
                G_CALLBACK(on_mw_reply_all), (MainWin *) w);
    tool_button(tb, "mail-forward", GTK_STOCK_REDO, _("Forward"), NULL,
                G_CALLBACK(on_mw_forward), (MainWin *) w);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    tool_button(tb, "edit-delete", GTK_STOCK_DELETE, _("Delete"), NULL,
                G_CALLBACK(on_mw_delete), (MainWin *) w);
    tbstyle_add(tb);
    return tb;
}

/* ---------- mensaje en ventana propia (doble clic) ---------- */

static void
on_msgwin_destroy(GtkWidget *w, MsgView *mv)
{
    msgview_free(mv);
}


static void
open_message_window(MainWin *mw, const char *path, guint32 uid)
{
    MsgView   *mv = msgview_new();
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *vb = gtk_vbox_new(FALSE, 0);
    GError    *err = NULL;
    char      *title;
    MsgWin    *ctx = g_new0(MsgWin, 1);

    ctx->mw = mw;
    ctx->win = win;
    ctx->path = g_strdup(path);
    ctx->acc = g_strdup(mw->imap_acc);
    ctx->folder = g_strdup(mw->imap_folder);
    ctx->uid = uid;
    g_object_set_data_full(G_OBJECT(win), "ctx", ctx, (GDestroyNotify) msgwin_free);
    gtk_window_set_default_size(GTK_WINDOW(win), 820, 620);
    gtk_container_add(GTK_CONTAINER(win), vb);
    gtk_box_pack_start(GTK_BOX(vb), msgwin_toolbar(ctx), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), msgview_widget(mv), TRUE, TRUE, 0);
    msgview_set_thumbnails(mv, mw->show_thumbs);
    g_signal_connect(win, "destroy", G_CALLBACK(on_msgwin_destroy), mv);
    if (!msgview_show_file(mv, path, &err)) {
        set_status(mw, _("Error: %s"), err->message);
        g_clear_error(&err);
        gtk_widget_destroy(win);
        return;
    }
    title = msgview_title(mv);
    gtk_window_set_title(GTK_WINDOW(win), title);
    g_free(title);
    gtk_widget_show_all(win);
}

static void
on_message_activated(GtkTreeView *tv, GtkTreePath *p, GtkTreeViewColumn *c, MainWin *mw)
{
    GtkTreeModel *model = gtk_tree_view_get_model(tv);
    GtkTreeIter   it;
    char         *path;
    guint         uid;

    if (!gtk_tree_model_get_iter(model, &it, p))
        return;
    path = row_path(mw, &it);
    gtk_tree_model_get(model, &it, L_UID, &uid, -1);
    if (in_drafts_folder(mw)) {
        /* en Borradores, doble clic sigue escribiendo el borrador */
        start_compose(mw, COMPOSE_DRAFT);
    } else {
        open_message_window(mw, path, uid);
    }
    g_free(path);
}

/* Primera vez sin cuentas: ofrecer el asistente (una sola vez) */
void
mainwin_first_run(MainWin *mw)
{
    GKeyFile  *kf = g_key_file_new();
    char      *path = config_path(), *dir, *data;
    GtkWidget *d;
    gint       r;

    if (accounts_get()->len > 0)
        goto out;
    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    if (g_key_file_get_boolean(kf, "general", "asistente_ofrecido", NULL))
        goto out;

    d = gtk_message_dialog_new(GTK_WINDOW(mw->window), GTK_DIALOG_MODAL,
                               GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
                               _("Welcome to PelicanMail!"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        _("You have not set up any email account yet. Do you want to do it "
          "now? You can always do it later from the Accounts button."));
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Not now"), GTK_RESPONSE_CANCEL,
                           _("_Set Up an Account"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);

    g_key_file_set_boolean(kf, "general", "asistente_ofrecido", TRUE);
    dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    data = g_key_file_to_data(kf, NULL, NULL);
    g_file_set_contents(path, data, -1, NULL);
    g_free(data);
    g_free(dir);

    if (r == GTK_RESPONSE_ACCEPT)
        on_new_account(NULL, mw);
out:
    g_key_file_free(kf);
    g_free(path);
}

/* ====================================================================
 * Operaciones sobre los mensajes seleccionados
 * ==================================================================== */

/* Referencias a las filas seleccionadas: siguen valiendo aunque se borren
 * otras filas mientras se recorren */
static GList *
selected_refs(MainWin *mw)
{
    GtkTreeModel *m;
    GList        *rows = gtk_tree_selection_get_selected_rows(
                             gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)), &m);
    GList        *refs = NULL, *l;
    for (l = rows; l; l = l->next)
        refs = g_list_append(refs, gtk_tree_row_reference_new(m, l->data));
    g_list_free_full(rows, (GDestroyNotify) gtk_tree_path_free);
    return refs;
}

static void
refs_free(GList *refs)
{
    g_list_free_full(refs, (GDestroyNotify) gtk_tree_row_reference_free);
}

static gboolean
ref_iter(MainWin *mw, GtkTreeRowReference *r, GtkTreeIter *it)
{
    GtkTreePath *p = gtk_tree_row_reference_get_path(r);
    gboolean     ok = p && gtk_tree_model_get_iter(GTK_TREE_MODEL(mw->list), it, p);
    gtk_tree_path_free(p);
    return ok;
}

/* "3,5,9" con los UID de las filas (IMAP) */
static char *
refs_uidset(MainWin *mw, GList *refs)
{
    GString *s = g_string_new(NULL);
    GList   *l;
    for (l = refs; l; l = l->next) {
        GtkTreeIter it;
        guint       uid = 0;
        if (ref_iter(mw, l->data, &it))
            gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_UID, &uid, -1);
        if (uid)
            g_string_append_printf(s, "%s%u", s->len ? "," : "", uid);
    }
    return g_string_free(s, FALSE);
}

/* Quita las filas de la lista y deja seleccionada la que sigue */
static void
remove_rows(MainWin *mw, GList *refs)
{
    GtkTreePath *next = NULL;
    GList       *l;

    for (l = refs; l; l = l->next) {
        GtkTreeIter it;
        char       *path;
        if (!ref_iter(mw, l->data, &it))
            continue;
        if (next)
            gtk_tree_path_free(next);
        next = gtk_tree_model_get_path(GTK_TREE_MODEL(mw->list), &it);
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_PATH, &path, -1);
        if (!g_strcmp0(path, mw->current_path)) {
            msgview_clear(mw->mv);
            g_clear_pointer(&mw->current_path, g_free);
        }
        g_free(path);
        gtk_list_store_remove(mw->list, &it);
    }
    if (next) {
        GtkTreeIter it;
        /* la fila que ocupa ese lugar, o la última */
        if (!gtk_tree_model_get_iter(GTK_TREE_MODEL(mw->list), &it, next))
            gtk_tree_path_prev(next);
        if (gtk_tree_model_get_iter(GTK_TREE_MODEL(mw->list), &it, next))
            gtk_tree_view_set_cursor(GTK_TREE_VIEW(mw->list_view), next, NULL, FALSE);
        gtk_tree_path_free(next);
    }
}

/* ---------- importante ---------- */

static void
set_flagged(MainWin *mw, GList *refs, gboolean on)
{
    GList *l;

    if (mw->imap_acc) {
        char *uidset = refs_uidset(mw, refs);
        if (*uidset) {
            Account *a = find_account(mw->imap_acc);
            if (a && ensure_started(mw, a, TRUE))
                mailsync_set_flag(mw->imap_acc, mw->imap_folder, uidset, 'F', on);
            else
                set_status(mw, _("Offline: the mark will be lost when reconnecting"));
        }
        g_free(uidset);
    }
    for (l = refs; l; l = l->next) {
        GtkTreeIter it;
        char       *path;
        if (!ref_iter(mw, l->data, &it))
            continue;
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_PATH, &path, -1);
        if (mw->imap_acc) {
            SyncEntry *e = mw->entry_info ? g_hash_table_lookup(mw->entry_info, path) : NULL;
            if (e)
                e->flagged = on;
        } else {
            char *np = local_set_flagged(path, on);
            if (!g_strcmp0(path, mw->current_path)) {
                g_free(mw->current_path);
                mw->current_path = g_strdup(np);
            }
            gtk_list_store_set(mw->list, &it, L_PATH, np, -1);
            g_free(np);
        }
        gtk_list_store_set(mw->list, &it, L_FLAGGED, on, L_BG, on ? FLAG_BG : NULL, -1);
        g_free(path);
    }
}

static void
on_toggle_flag(GtkWidget *w, MainWin *mw)
{
    GList      *refs = selected_refs(mw);
    GtkTreeIter it;
    gboolean    on = FALSE;

    if (refs && ref_iter(mw, refs->data, &it))
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_FLAGGED, &on, -1);
    if (refs)
        set_flagged(mw, refs, !on);
    refs_free(refs);
}

/* ---------- leído / no leído (IMAP) ---------- */

static void
on_toggle_unread(GtkWidget *w, MainWin *mw)
{
    GList      *refs = selected_refs(mw), *l;
    GtkTreeIter it;
    gboolean    unread = FALSE;
    char       *uidset;

    if (!mw->imap_acc || !refs) {
        refs_free(refs);
        return;
    }
    if (ref_iter(mw, refs->data, &it))
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_UNREAD, &unread, -1);
    unread = !unread;
    uidset = refs_uidset(mw, refs);
    mailsync_set_flag(mw->imap_acc, mw->imap_folder, uidset, 'S', !unread);
    for (l = refs; l; l = l->next)
        if (ref_iter(mw, l->data, &it))
            gtk_list_store_set(mw->list, &it, L_UNREAD, unread,
                               L_WEIGHT, unread ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, -1);
    g_free(uidset);
    refs_free(refs);
}

/* ---------- archivos locales ---------- */

/* Carpeta local de papelera: «trash» de Sylpheed, «Trash», «Papelera» */
static char *
local_trash(MainWin *mw)
{
    const char *names[] = { "trash", "Trash", "Papelera", "papelera", ".Trash", NULL };
    int         i;
    if (!mw->root)
        return NULL;
    for (i = 0; names[i]; i++) {
        char *d = g_build_filename(mw->root, names[i], NULL);
        if (g_file_test(d, G_FILE_TEST_IS_DIR))
            return d;
        g_free(d);
    }
    return NULL;
}

static char *
current_local_dir(MainWin *mw)
{
    if (mw->imap_acc || !mw->current_key || g_str_has_prefix(mw->current_key, ACCOUNT_PREFIX))
        return NULL;
    return g_strdup(mw->current_key);
}

/* ---------- mover ---------- */

/* Clave del árbol -> cuenta y carpeta IMAP (o NULL si es local) */
static gboolean
split_imap_key(const char *key, char **acc, char **folder)
{
    const char *nl;
    if (!g_str_has_prefix(key, IMAP_PREFIX) || !(nl = strchr(key, '\n')))
        return FALSE;
    *acc = g_strndup(key + strlen(IMAP_PREFIX), nl - key - strlen(IMAP_PREFIX));
    *folder = g_strdup(nl + 1);
    return TRUE;
}

static char *
folder_label(const char *key)
{
    char *acc, *folder, *r;
    if (split_imap_key(key, &acc, &folder)) {
        r = g_ascii_strcasecmp(folder, "INBOX") ? imap_mutf7_to_utf8(folder)
                                                : g_strdup(_("Inbox"));
        g_free(acc); g_free(folder);
        return r;
    }
    return g_path_get_basename(key);
}

/* Copia o mueve las filas a la carpeta 'dest_key' del árbol. Cubre IMAP
 * dentro de una cuenta (lo hace el servidor), IMAP entre cuentas y entre
 * IMAP y carpetas locales (se bajan los mensajes que falten) y local a
 * local. Al mover, el original se borra cuando el destino ya lo guardó. */
static void
transfer_refs(MainWin *mw, GList *refs, const char *dest_key, gboolean move)
{
    char    *dacc = NULL, *dfolder = NULL;
    gboolean dimap = split_imap_key(dest_key, &dacc, &dfolder);
    char    *label = folder_label(dest_key);
    guint    n = g_list_length(refs), skipped = 0, sent = 0;
    GList   *done = NULL, *l;

    if (!refs || !g_strcmp0(dest_key, mw->current_key) ||
        g_str_has_prefix(dest_key, ACCOUNT_PREFIX))
        goto out;

    if (mw->imap_acc) {
        char    *uidset = refs_uidset(mw, refs);
        Account *src = find_account(mw->imap_acc);
        Account *dst = dimap ? find_account(dacc) : NULL;

        if (!src || !ensure_started(mw, src, TRUE) ||
            (dimap && (!dst || !ensure_started(mw, dst, TRUE)))) {
            set_status(mw, _("Offline: cannot copy or move messages on the server"));
        } else if (dimap && !strcmp(dacc, mw->imap_acc)) {
            /* misma cuenta: lo hace el servidor */
            if (move)
                mailsync_move(mw->imap_acc, mw->imap_folder, uidset, dfolder);
            else
                mailsync_copy(mw->imap_acc, mw->imap_folder, uidset, dfolder);
            done = g_list_copy(refs);
        } else {
            /* otra cuenta o carpeta local: el hilo de la cuenta baja los
             * mensajes completos y los pasa al destino */
            mailsync_transfer(mw->imap_acc, mw->imap_folder, uidset,
                              dimap ? dacc : NULL, dimap ? dfolder : dest_key, move);
            done = g_list_copy(refs);
            sent = n;
        }
        g_free(uidset);
    } else if (dimap) {
        /* carpeta local -> servidor: APPEND; al mover, el archivo se borra
         * recién cuando el servidor lo guardó */
        Account *a = find_account(dacc);
        if (!a || !ensure_started(mw, a, TRUE)) {
            set_status(mw, _("Offline: cannot copy or move messages on the server"));
            goto out;
        }
        for (l = refs; l; l = l->next) {
            GtkTreeIter it;
            char       *path, *buf;
            gsize       len;
            if (!ref_iter(mw, l->data, &it))
                continue;
            gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_PATH, &path, -1);
            if (g_file_get_contents(path, &buf, &len, NULL)) {
                GBytes *b = g_bytes_new_take(buf, len);
                if (move)
                    mailsync_append_move(dacc, dfolder, "\\Seen", b, path);
                else
                    mailsync_append(dacc, dfolder, "\\Seen", b);
                g_bytes_unref(b);
                done = g_list_append(done, l->data);
            } else {
                skipped++;
            }
            g_free(path);
        }
    } else {
        for (l = refs; l; l = l->next) {
            GtkTreeIter it;
            char       *path, *np;
            if (!ref_iter(mw, l->data, &it))
                continue;
            gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_PATH, &path, -1);
            if ((np = local_store_file(path, dest_key, move))) {
                done = g_list_append(done, l->data);
                g_free(np);
            } else {
                skipped++;
            }
            g_free(path);
        }
    }

    if (done) {
        guint m = g_list_length(done);
        if (move)
            remove_rows(mw, done);
        if (sent)
            set_status(mw, move ? ngettext("Moving %u message to %s…",
                                           "Moving %u messages to %s…", m)
                                : ngettext("Copying %u message to %s…",
                                           "Copying %u messages to %s…", m), m, label);
        else
            set_status(mw, move ? ngettext("%u message moved to %s",
                                           "%u messages moved to %s", m)
                                : ngettext("%u message copied to %s",
                                           "%u messages copied to %s", m), m, label);
    }
    if (skipped)
        set_status(mw, _("%u of %u messages could not be copied (write error)"), skipped, n);
    g_list_free(done);
out:
    g_free(label);
    g_free(dacc);
    g_free(dfolder);
}

static void
move_refs(MainWin *mw, GList *refs, const char *dest_key)
{
    transfer_refs(mw, refs, dest_key, TRUE);
}

/* ---------- borrar ---------- */

static gboolean
confirm(MainWin *mw, const char *primary, const char *secondary, const char *ok_label)
{
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(mw->window), GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "%s", primary);
    gint       r;
    if (secondary)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", secondary);
    gtk_dialog_add_buttons(GTK_DIALOG(d), GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                           ok_label, GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    return r == GTK_RESPONSE_ACCEPT;
}

static void
delete_refs(MainWin *mw, GList *refs)
{
    guint n = g_list_length(refs);
    char *q;

    if (!n)
        return;
    if (mw->imap_acc) {
        char *trash = mailsync_special_folder(mw->imap_acc, "\\Trash");
        if (trash && g_strcmp0(trash, mw->imap_folder)) {
            char *key = g_strconcat(IMAP_PREFIX, mw->imap_acc, "\n", trash, NULL);
            move_refs(mw, refs, key);
            g_free(key);
        } else {
            q = g_strdup_printf(ngettext("Delete %u message forever?",
                                         "Delete %u messages forever?", n), n);
            if (confirm(mw, q, trash ? NULL : _("This account has no Trash folder."),
                        _("_Delete Forever"))) {
                char *uidset = refs_uidset(mw, refs);
                mailsync_move(mw->imap_acc, mw->imap_folder, uidset, NULL);
                g_free(uidset);
                remove_rows(mw, refs);
            }
            g_free(q);
        }
        g_free(trash);
    } else {
        char *trash = local_trash(mw), *cur = current_local_dir(mw);
        if (trash && g_strcmp0(trash, cur)) {
            move_refs(mw, refs, trash);
        } else {
            q = g_strdup_printf(ngettext("Delete %u message forever?",
                                         "Delete %u messages forever?", n), n);
            if (confirm(mw, q, NULL, _("_Delete Forever"))) {
                GList *l;
                for (l = refs; l; l = l->next) {
                    GtkTreeIter it;
                    char       *path;
                    if (!ref_iter(mw, l->data, &it))
                        continue;
                    gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_PATH, &path, -1);
                    g_unlink(path);
                    g_free(path);
                }
                remove_rows(mw, refs);
            }
            g_free(q);
        }
        g_free(trash);
        g_free(cur);
    }
}

static void
on_delete(GtkWidget *w, MainWin *mw)
{
    GList *refs = selected_refs(mw);
    delete_refs(mw, refs);
    refs_free(refs);
}

/* ---------- redactar, responder, reenviar ---------- */

/* Mensaje seleccionado para responder/reenviar; si solo están los
 * encabezados, primero se baja (y la acción sigue al llegar) */
static gboolean
selected_message(MainWin *mw, char **path, guint *uid)
{
    GtkTreeIter it;
    if (n_selected(mw) < 1 || !first_selected(mw, &it))
        return FALSE;
    *path = row_path(mw, &it);
    gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_UID, uid, -1);
    return TRUE;
}

static const char *
compose_account(MainWin *mw)
{
    Account *a = mw->imap_acc ? find_account(mw->imap_acc) : NULL;
    return a ? a->id : NULL;
}

static void
start_compose(MainWin *mw, ComposeMode mode)
{
    char *path = NULL;
    guint uid = 0;

    if (mode == COMPOSE_NEW) {
        compose_open(GTK_WINDOW(mw->window), COMPOSE_NEW, NULL, compose_account(mw), NULL, 0);
        return;
    }
    if (!selected_message(mw, &path, &uid)) {
        set_status(mw, _("Select a message first"));
        return;
    }
    if (mw->imap_acc && strstr(path, G_DIR_SEPARATOR_S ".encabezados" G_DIR_SEPARATOR_S)) {
        mw->pending_uid = uid;
        mw->pending_compose = mode;
        set_status(mw, _("Downloading the message…"));
        mailsync_fetch_body(mw->imap_acc, mw->imap_folder, uid);
    } else {
        compose_open(GTK_WINDOW(mw->window), mode, path, compose_account(mw),
                     mw->imap_folder, uid);
    }
    g_free(path);
}

static void on_compose(GtkWidget *w, MainWin *mw)   { start_compose(mw, COMPOSE_NEW); }

static void
addrbook_write(const char *addresses, gpointer data)
{
    MainWin *mw = data;
    compose_open_to(GTK_WINDOW(mw->window), compose_account(mw), addresses);
}

static void
on_addrbook(GtkWidget *w, MainWin *mw)
{
    addrbook_window(GTK_WINDOW(mw->window), NULL, NULL);
}

static gboolean
in_drafts_folder(MainWin *mw)
{
    if (mw->imap_acc) {
        char    *d = mailsync_special_folder(mw->imap_acc, "\\Drafts");
        gboolean r = d && !g_strcmp0(d, mw->imap_folder);
        g_free(d);
        return r;
    } else if (mw->current_key) {
        char    *base = g_path_get_basename(mw->current_key);
        gboolean r = !g_ascii_strcasecmp(base, "draft") || !g_ascii_strcasecmp(base, "drafts") ||
                     !g_ascii_strcasecmp(base, "borradores");
        g_free(base);
        return r;
    }
    return FALSE;
}
static void on_reply(GtkWidget *w, MainWin *mw)     { start_compose(mw, COMPOSE_REPLY); }
static void on_reply_all(GtkWidget *w, MainWin *mw) { start_compose(mw, COMPOSE_REPLY_ALL); }
static void on_forward(GtkWidget *w, MainWin *mw)   { start_compose(mw, COMPOSE_FORWARD); }

/* ---------- menú del clic derecho ---------- */

static void
on_move_item(GtkWidget *item, MainWin *mw)
{
    const char *key = g_object_get_data(G_OBJECT(item), "key");
    gboolean    copy = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "copy"));
    GList      *refs = selected_refs(mw);
    transfer_refs(mw, refs, key, !copy);
    refs_free(refs);
}

/* Submenú «Mover a» con la misma forma que el árbol de carpetas */
static void
build_move_menu(MainWin *mw, GtkWidget *menu, GtkTreeIter *parent, gboolean copy)
{
    GtkTreeIter it;
    gboolean    valid = gtk_tree_model_iter_children(GTK_TREE_MODEL(mw->folders), &it, parent);

    while (valid) {
        char      *name, *key, *plain = NULL;
        GtkWidget *item;
        gtk_tree_model_get(GTK_TREE_MODEL(mw->folders), &it, F_NAME, &name, F_PATH, &key, -1);
        pango_parse_markup(name, -1, 0, NULL, &plain, NULL, NULL);
        item = gtk_menu_item_new_with_label(plain ? plain : name);
        if (gtk_tree_model_iter_has_child(GTK_TREE_MODEL(mw->folders), &it)) {
            GtkWidget *sub = gtk_menu_new();
            if (!g_str_has_prefix(key, ACCOUNT_PREFIX)) {
                /* la carpeta misma, además de sus subcarpetas */
                GtkWidget *self = gtk_menu_item_new_with_label(plain ? plain : name);
                g_object_set_data_full(G_OBJECT(self), "key", g_strdup(key), g_free);
                g_object_set_data(G_OBJECT(self), "copy", GINT_TO_POINTER(copy));
                g_signal_connect(self, "activate", G_CALLBACK(on_move_item), mw);
                gtk_widget_set_sensitive(self, g_strcmp0(key, mw->current_key) != 0);
                gtk_menu_shell_append(GTK_MENU_SHELL(sub), self);
                gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new());
            }
            build_move_menu(mw, sub, &it, copy);
            gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), sub);
        } else if (g_str_has_prefix(key, ACCOUNT_PREFIX)) {
            gtk_widget_set_sensitive(item, FALSE);
        } else {
            g_object_set_data_full(G_OBJECT(item), "key", g_strdup(key), g_free);
            g_object_set_data(G_OBJECT(item), "copy", GINT_TO_POINTER(copy));
            g_signal_connect(item, "activate", G_CALLBACK(on_move_item), mw);
            gtk_widget_set_sensitive(item, g_strcmp0(key, mw->current_key) != 0);
        }
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
        g_free(name); g_free(key); g_free(plain);
        valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(mw->folders), &it);
    }
}

static GtkWidget *
menu_add(GtkWidget *menu, const char *stock, const char *label, GCallback cb, MainWin *mw)
{
    GtkWidget *item = gtk_image_menu_item_new_with_mnemonic(label);
    if (stock)
        gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(item),
                                      gtk_image_new_from_stock(stock, GTK_ICON_SIZE_MENU));
    if (cb)
        g_signal_connect(item, "activate", cb, mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    return item;
}

static void
popup_list_menu(MainWin *mw, GdkEventButton *ev)
{
    GtkWidget  *menu = gtk_menu_new(), *item, *sub;
    int         n = n_selected(mw);
    GtkTreeIter it;
    gboolean    flagged = FALSE, unread = FALSE;

    if (first_selected(mw, &it))
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_FLAGGED, &flagged,
                           L_UNREAD, &unread, -1);
    item = menu_add(menu, GTK_STOCK_UNDO, _("_Reply"), G_CALLBACK(on_reply), mw);
    gtk_widget_set_sensitive(item, n == 1);
    item = menu_add(menu, NULL, _("Reply to _All"), G_CALLBACK(on_reply_all), mw);
    gtk_widget_set_sensitive(item, n == 1);
    item = menu_add(menu, GTK_STOCK_REDO, _("_Forward"), G_CALLBACK(on_forward), mw);
    gtk_widget_set_sensitive(item, n == 1);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    menu_add(menu, NULL, flagged ? _("Remove _Important Mark") : _("Mark as _Important"),
             G_CALLBACK(on_toggle_flag), mw);
    if (mw->imap_acc)
        menu_add(menu, NULL, unread ? _("Mark as R_ead") : _("Mark as _Unread"),
                 G_CALLBACK(on_toggle_unread), mw);
    item = menu_add(menu, NULL, _("_Move To"), NULL, mw);
    sub = gtk_menu_new();
    build_move_menu(mw, sub, NULL, FALSE);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), sub);
    item = menu_add(menu, NULL, _("_Copy To"), NULL, mw);
    sub = gtk_menu_new();
    build_move_menu(mw, sub, NULL, TRUE);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    menu_add(menu, GTK_STOCK_DELETE, _("_Delete"), G_CALLBACK(on_delete), mw);
    gtk_widget_show_all(menu);
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, NULL, NULL,
                   ev ? ev->button : 0, ev ? ev->time : gtk_get_current_event_time());
}

/* ---------- clics y teclas en la lista ---------- */

static gboolean
on_list_button(GtkWidget *w, GdkEventButton *ev, MainWin *mw)
{
    GtkTreeView       *tv = GTK_TREE_VIEW(w);
    GtkTreeSelection  *sel = gtk_tree_view_get_selection(tv);
    GtkTreePath       *p = NULL;
    GtkTreeViewColumn *col = NULL;
    gboolean           handled = FALSE;

    if (ev->window != gtk_tree_view_get_bin_window(tv) || ev->type != GDK_BUTTON_PRESS ||
        !gtk_tree_view_get_path_at_pos(tv, ev->x, ev->y, &p, &col, NULL, NULL))
        return FALSE;

    if (ev->button == 1 && col == mw->col_flag &&
        !(ev->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK))) {
        /* clic en «!»: marcar o desmarcar solo esa fila */
        GtkTreeIter          it;
        gboolean             on;
        GtkTreeRowReference *r = gtk_tree_row_reference_new(GTK_TREE_MODEL(mw->list), p);
        GList               *one = g_list_append(NULL, r);
        gtk_tree_model_get_iter(GTK_TREE_MODEL(mw->list), &it, p);
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_FLAGGED, &on, -1);
        set_flagged(mw, one, !on);
        refs_free(one);
        handled = TRUE;
    } else if (ev->button == 3) {
        if (!gtk_tree_selection_path_is_selected(sel, p)) {
            gtk_tree_selection_unselect_all(sel);
            gtk_tree_view_set_cursor(tv, p, NULL, FALSE);
        }
        popup_list_menu(mw, ev);
        handled = TRUE;
    } else if (ev->button == 1 && !(ev->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) &&
               gtk_tree_selection_path_is_selected(sel, p) &&
               gtk_tree_selection_count_selected_rows(sel) > 1) {
        /* clic sobre una selección múltiple: no deseleccionar todavía, por si
         * es el comienzo de un arrastre (se resuelve al soltar) */
        mw->drag_pending = TRUE;
        handled = TRUE;
    }
    gtk_tree_path_free(p);
    return handled;
}

static gboolean
on_list_release(GtkWidget *w, GdkEventButton *ev, MainWin *mw)
{
    GtkTreePath *p = NULL;

    if (!mw->drag_pending)
        return FALSE;
    mw->drag_pending = FALSE;
    if (gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), ev->x, ev->y, &p, NULL, NULL, NULL)) {
        gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(w)));
        gtk_tree_view_set_cursor(GTK_TREE_VIEW(w), p, NULL, FALSE);
        gtk_tree_path_free(p);
    }
    return FALSE;
}

static gboolean
on_list_key(GtkWidget *w, GdkEventKey *ev, MainWin *mw)
{
    if (ev->keyval == GDK_KEY_Delete || ev->keyval == GDK_KEY_KP_Delete) {
        on_delete(w, mw);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Menu) {
        popup_list_menu(mw, NULL);
        return TRUE;
    }
    return FALSE;
}

/* ---------- arrastrar mensajes a una carpeta ---------- */

static const GtkTargetEntry msg_targets[] = {
    { "application/x-pelicanmail-messages", GTK_TARGET_SAME_APP, 0 }
};

static void
on_drag_begin(GtkWidget *w, GdkDragContext *ctx, MainWin *mw)
{
    mw->drag_pending = FALSE;
    gtk_drag_set_icon_stock(ctx, n_selected(mw) > 1 ? GTK_STOCK_DND_MULTIPLE : GTK_STOCK_DND,
                            -4, -4);
}

static void
on_drag_get(GtkWidget *w, GdkDragContext *ctx, GtkSelectionData *sd, guint info,
            guint time, MainWin *mw)
{
    /* los datos reales son la selección actual de la lista */
    gtk_selection_data_set(sd, gtk_selection_data_get_target(sd), 8, (const guchar *) "1", 1);
}

static char *
folder_key_at(MainWin *mw, int x, int y)
{
    GtkTreePath *p = NULL;
    GtkTreeIter  it;
    char        *key = NULL;
    if (gtk_tree_view_get_dest_row_at_pos(GTK_TREE_VIEW(mw->folder_view), x, y, &p, NULL) &&
        gtk_tree_model_get_iter(GTK_TREE_MODEL(mw->folders), &it, p))
        gtk_tree_model_get(GTK_TREE_MODEL(mw->folders), &it, F_PATH, &key, -1);
    if (p)
        gtk_tree_path_free(p);
    if (key && (g_str_has_prefix(key, ACCOUNT_PREFIX) || !g_strcmp0(key, mw->current_key)))
        g_clear_pointer(&key, g_free);
    return key;
}

static gboolean
on_folder_drag_motion(GtkWidget *w, GdkDragContext *ctx, int x, int y, guint time,
                      MainWin *mw)
{
    char        *key = folder_key_at(mw, x, y);
    GtkTreePath *p = NULL;

    if (key && gtk_tree_view_get_dest_row_at_pos(GTK_TREE_VIEW(w), x, y, &p, NULL)) {
        GdkModifierType mods = 0;
        gdk_window_get_pointer(gtk_widget_get_window(w), NULL, NULL, &mods);
        gtk_tree_view_set_drag_dest_row(GTK_TREE_VIEW(w), p, GTK_TREE_VIEW_DROP_INTO_OR_AFTER);
        gdk_drag_status(ctx, (mods & GDK_CONTROL_MASK) ? GDK_ACTION_COPY : GDK_ACTION_MOVE, time);
    } else {
        gtk_tree_view_set_drag_dest_row(GTK_TREE_VIEW(w), NULL, 0);
        gdk_drag_status(ctx, 0, time);
    }
    if (p)
        gtk_tree_path_free(p);
    g_free(key);
    return TRUE;
}

static void
on_folder_drag_leave(GtkWidget *w, GdkDragContext *ctx, guint time, MainWin *mw)
{
    gtk_tree_view_set_drag_dest_row(GTK_TREE_VIEW(w), NULL, 0);
}

/* Al soltar: Ctrl copia, Mayús mueve; sin teclas, un menú pregunta */
typedef struct {
    MainWin *mw;
    char    *key;
    GList   *refs;
} DropAsk;

static void
drop_ask_free(DropAsk *d)
{
    g_free(d->key);
    refs_free(d->refs);
    g_free(d);
}

static void
on_drop_choice(GtkWidget *item, DropAsk *d)
{
    gboolean copy = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "copy"));
    transfer_refs(d->mw, d->refs, d->key, !copy);
}

static gboolean
drop_ask_free_idle(gpointer d)
{
    drop_ask_free(d);
    return FALSE;
}

static void
on_drop_menu_done(GtkWidget *menu, DropAsk *d)
{
    /* «selection-done» puede llegar antes de «activate»: liberar después */
    g_idle_add_full(G_PRIORITY_LOW, drop_ask_free_idle, d, NULL);
}

static gboolean
show_drop_menu(gpointer data)
{
    DropAsk   *d = data;
    GtkWidget *menu = gtk_menu_new(), *it;
    char      *label = folder_label(d->key);
    char      *t;
    guint      n = g_list_length(d->refs);

    t = g_strdup_printf(ngettext("%u message → %s", "%u messages → %s", n), n, label);
    it = gtk_menu_item_new_with_label(t);
    gtk_widget_set_sensitive(it, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    it = gtk_image_menu_item_new_with_mnemonic(_("_Move Here"));
    gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(it),
        gtk_image_new_from_stock(GTK_STOCK_GO_FORWARD, GTK_ICON_SIZE_MENU));
    g_signal_connect(it, "activate", G_CALLBACK(on_drop_choice), d);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    it = gtk_image_menu_item_new_with_mnemonic(_("_Copy Here"));
    gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(it),
        gtk_image_new_from_stock(GTK_STOCK_COPY, GTK_ICON_SIZE_MENU));
    g_object_set_data(G_OBJECT(it), "copy", GINT_TO_POINTER(TRUE));
    g_signal_connect(it, "activate", G_CALLBACK(on_drop_choice), d);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    it = gtk_image_menu_item_new_from_stock(GTK_STOCK_CANCEL, NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    g_signal_connect(menu, "selection-done", G_CALLBACK(on_drop_menu_done), d);
    gtk_widget_show_all(menu);
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, NULL, NULL, 0, gtk_get_current_event_time());
    g_free(label);
    g_free(t);
    return FALSE;
}

static gboolean
on_folder_drag_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y, guint time,
                    MainWin *mw)
{
    char           *key = folder_key_at(mw, x, y);
    GdkModifierType mods = 0;

    gtk_tree_view_set_drag_dest_row(GTK_TREE_VIEW(w), NULL, 0);
    gdk_window_get_pointer(gtk_widget_get_window(w), NULL, NULL, &mods);
    gtk_drag_finish(ctx, key != NULL, FALSE, time);
    if (key) {
        GList *refs = selected_refs(mw);
        if (mods & GDK_CONTROL_MASK) {
            transfer_refs(mw, refs, key, FALSE);
            refs_free(refs);
        } else if (mods & GDK_SHIFT_MASK) {
            transfer_refs(mw, refs, key, TRUE);
            refs_free(refs);
        } else {
            DropAsk *d = g_new0(DropAsk, 1);
            d->mw = mw;
            d->key = key;
            d->refs = refs;
            key = NULL;
            g_idle_add(show_drop_menu, d);   /* después de terminar el arrastre */
        }
    }
    g_free(key);
    return TRUE;
}

/* ====================================================================
 * Filtro de la lista (cuadro de texto arriba de los mensajes)
 * ==================================================================== */

static void
apply_filter(MainWin *mw)
{
    const char *t = gtk_entry_get_text(GTK_ENTRY(mw->filter_entry));
    char       *trim = g_strstrip(g_strdup(t));
    guint       keep = selected_uid(mw);

    if (mw->filter_timer) {
        g_source_remove(mw->filter_timer);
        mw->filter_timer = 0;
    }
    g_clear_pointer(&mw->filter_text, g_free);
    g_clear_pointer(&mw->filter_raw, g_free);
    g_clear_pointer(&mw->filter_uids, g_hash_table_destroy);
    mw->filter_waiting = FALSE;
    if (*trim) {
        mw->filter_raw = g_strdup(trim);
        mw->filter_text = g_utf8_casefold(trim, -1);
    }
    g_free(trim);

    if (mw->imap_acc) {
        if (mw->filter_text && (mw->filter_fields & FILTER_BODY)) {
            Account *a = find_account(mw->imap_acc);
            if (a && ensure_started(mw, a, FALSE)) {
                /* el contenido lo busca el servidor; mientras tanto se ve lo
                 * que coincide en asunto, remitente o destinatarios */
                mw->filter_waiting = TRUE;
                mailsync_search(mw->imap_acc, mw->imap_folder, mw->filter_raw);
            }
        }
        load_imap_list(mw, keep);
        if (mw->filter_waiting)
            set_status(mw, _("Searching the message contents on the server…"));
        else if (mw->filter_text && (mw->filter_fields & FILTER_BODY))
            set_status(mw, _("Offline: the contents cannot be searched, only subject, "
                             "sender and recipients"));
    } else if (mw->current_key && !g_str_has_prefix(mw->current_key, ACCOUNT_PREFIX)) {
        load_folder(mw, mw->current_key);
    }
}

static gboolean
filter_timeout(gpointer data)
{
    MainWin *mw = data;
    mw->filter_timer = 0;
    apply_filter(mw);
    return FALSE;
}

static void
on_filter_changed(GtkEditable *e, MainWin *mw)
{
    /* esperar a que termine de escribir */
    if (mw->filter_timer)
        g_source_remove(mw->filter_timer);
    mw->filter_timer = g_timeout_add(400, filter_timeout, mw);
}

static void
on_filter_activate(GtkEntry *e, MainWin *mw)
{
    apply_filter(mw);
}

static void
on_filter_icon(GtkEntry *e, GtkEntryIconPosition pos, GdkEvent *ev, MainWin *mw)
{
    if (pos == GTK_ENTRY_ICON_SECONDARY)
        gtk_entry_set_text(e, "");
}

static gboolean
on_filter_key(GtkWidget *w, GdkEventKey *ev, MainWin *mw)
{
    if (ev->keyval == GDK_KEY_Escape) {
        gtk_entry_set_text(GTK_ENTRY(w), "");
        apply_filter(mw);
        gtk_widget_grab_focus(mw->list_view);
        return TRUE;
    }
    return FALSE;
}

/* Al cambiar de carpeta el filtro se limpia (sin recargar dos veces) */
static void
filter_reset(MainWin *mw)
{
    if (!mw->filter_entry)
        return;
    if (mw->filter_timer) {
        g_source_remove(mw->filter_timer);
        mw->filter_timer = 0;
    }
    g_signal_handlers_block_by_func(mw->filter_entry, on_filter_changed, mw);
    gtk_entry_set_text(GTK_ENTRY(mw->filter_entry), "");
    g_signal_handlers_unblock_by_func(mw->filter_entry, on_filter_changed, mw);
    g_clear_pointer(&mw->filter_text, g_free);
    g_clear_pointer(&mw->filter_raw, g_free);
    g_clear_pointer(&mw->filter_uids, g_hash_table_destroy);
    mw->filter_waiting = FALSE;
}

static void
on_filter_field(GtkToggleButton *it, MainWin *mw)
{
    guint bit = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(it), "bit"));
    if (gtk_toggle_button_get_active(it))
        mw->filter_fields |= bit;
    else
        mw->filter_fields &= ~bit;
    if (!mw->filter_fields) {   /* al menos uno */
        g_signal_handlers_block_by_func(it, on_filter_field, mw);
        gtk_toggle_button_set_active(it, TRUE);
        g_signal_handlers_unblock_by_func(it, on_filter_field, mw);
        mw->filter_fields = bit;
        return;
    }
    conf_set_int("filtro", "campos", mw->filter_fields);
    if (mw->filter_text)
        apply_filter(mw);
}

static void
on_focus_filter(GtkWidget *w, MainWin *mw)
{
    gtk_widget_grab_focus(mw->filter_entry);
}

static GtkWidget *
build_filter_bar(MainWin *mw)
{
    GtkWidget *hb = gtk_hbox_new(FALSE, 4), *b, *l;

    mw->filter_fields = conf_get_int("filtro", "campos", FILTER_DEFAULT);
    gtk_container_set_border_width(GTK_CONTAINER(hb), 2);
    mw->filter_entry = gtk_entry_new();
    gtk_entry_set_icon_from_stock(GTK_ENTRY(mw->filter_entry), GTK_ENTRY_ICON_PRIMARY,
                                  GTK_STOCK_FIND);
    gtk_entry_set_icon_from_stock(GTK_ENTRY(mw->filter_entry), GTK_ENTRY_ICON_SECONDARY,
                                  GTK_STOCK_CLEAR);
    gtk_entry_set_icon_tooltip_text(GTK_ENTRY(mw->filter_entry), GTK_ENTRY_ICON_SECONDARY,
                                    _("Clear the filter (Esc)"));
    gtk_widget_set_tooltip_text(mw->filter_entry,
        _("Show only the messages that contain this text (Ctrl+F)"));
    g_signal_connect(mw->filter_entry, "changed", G_CALLBACK(on_filter_changed), mw);
    g_signal_connect(mw->filter_entry, "activate", G_CALLBACK(on_filter_activate), mw);
    g_signal_connect(mw->filter_entry, "icon-press", G_CALLBACK(on_filter_icon), mw);
    g_signal_connect(mw->filter_entry, "key-press-event", G_CALLBACK(on_filter_key), mw);
    l = gtk_label_new_with_mnemonic(_("_Filter:"));
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), mw->filter_entry);
    gtk_box_pack_start(GTK_BOX(hb), l, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(hb), mw->filter_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), gtk_vseparator_new(), FALSE, FALSE, 4);
    {
        static const struct { guint bit; const char *label; const char *tip; } f[] = {
            { FILTER_SUBJECT, N_("Subject"), NULL },
            { FILTER_FROM, N_("Sender"), NULL },
            { FILTER_TO, N_("Recipients"), N_("To and Cc") },
            { FILTER_BODY, N_("Contents"),
              N_("On IMAP accounts the server searches. On local folders every message "
                 "is read, which is slower in big folders.") },
        };
        guint i;
        for (i = 0; i < G_N_ELEMENTS(f); i++) {
            b = gtk_check_button_new_with_label(_(f[i].label));
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b),
                                         (mw->filter_fields & f[i].bit) != 0);
            g_object_set_data(G_OBJECT(b), "bit", GUINT_TO_POINTER(f[i].bit));
            if (f[i].tip)
                gtk_widget_set_tooltip_text(b, _(f[i].tip));
            g_signal_connect(b, "toggled", G_CALLBACK(on_filter_field), mw);
            gtk_box_pack_start(GTK_BOX(hb), b, FALSE, FALSE, 0);
        }
    }
    return hb;
}

/* ---------- construcción ---------- */

static GtkWidget *
add_menu_item(GtkWidget *menu, const char *stock, const char *label,
              GtkAccelGroup *accel, guint key, GdkModifierType mods,
              GCallback cb, MainWin *mw)
{
    GtkWidget *item = gtk_image_menu_item_new_with_mnemonic(label);
    if (stock)
        gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(item),
            gtk_image_new_from_stock(stock, GTK_ICON_SIZE_MENU));
    if (key)
        gtk_widget_add_accelerator(item, "activate", accel, key, mods, GTK_ACCEL_VISIBLE);
    g_signal_connect(item, "activate", cb, mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    return item;
}

static GtkWidget *
build_menubar(MainWin *mw, GtkAccelGroup *accel)
{
    GtkWidget *bar = gtk_menu_bar_new();
    GtkWidget *m, *top;

    m = gtk_menu_new();
    add_menu_item(m, GTK_STOCK_DIRECTORY, _("Open _Folder…"), accel, GDK_KEY_o,
                  GDK_CONTROL_MASK | GDK_SHIFT_MASK, G_CALLBACK(on_open_folder), mw);
    add_menu_item(m, GTK_STOCK_OPEN, _("Open _Message…"), accel, GDK_KEY_o,
                  GDK_CONTROL_MASK, G_CALLBACK(on_open_message), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_QUIT, _("_Quit"), accel, GDK_KEY_q,
                  GDK_CONTROL_MASK, G_CALLBACK(on_quit), mw);
    top = gtk_menu_item_new_with_mnemonic(_("_File"));
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);

    m = gtk_menu_new();
    add_menu_item(m, GTK_STOCK_PREFERENCES, _("_Accounts…"), accel, 0, 0,
                  G_CALLBACK(on_accounts), mw);
    add_menu_item(m, GTK_STOCK_ADD, _("_New Account…"), accel, 0, 0,
                  G_CALLBACK(on_new_account), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_FIND, _("_Filter Messages"), accel, GDK_KEY_f,
                  GDK_CONTROL_MASK, G_CALLBACK(on_focus_filter), mw);
    {
        GtkWidget *it = add_menu_item(m, NULL, _("Address _Book"), accel, GDK_KEY_b,
                                      GDK_CONTROL_MASK | GDK_SHIFT_MASK,
                                      G_CALLBACK(on_addrbook), mw);
        gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(it),
                                      gtk_image_new_from_pixbuf(icon_get(ICON_CONTACT)));
    }
    top = gtk_menu_item_new_with_mnemonic(_("_Edit"));
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);

    m = gtk_menu_new();
    add_menu_item(m, GTK_STOCK_EDIT, _("_Write a Message"), accel, GDK_KEY_n,
                  GDK_CONTROL_MASK, G_CALLBACK(on_compose), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_UNDO, _("_Reply"), accel, GDK_KEY_r,
                  GDK_CONTROL_MASK, G_CALLBACK(on_reply), mw);
    add_menu_item(m, NULL, _("Reply to _All"), accel, GDK_KEY_r,
                  GDK_CONTROL_MASK | GDK_SHIFT_MASK, G_CALLBACK(on_reply_all), mw);
    add_menu_item(m, GTK_STOCK_REDO, _("_Forward"), accel, GDK_KEY_l,
                  GDK_CONTROL_MASK, G_CALLBACK(on_forward), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, NULL, _("Mark as _Important"), accel, GDK_KEY_i,
                  GDK_CONTROL_MASK, G_CALLBACK(on_toggle_flag), mw);
    add_menu_item(m, NULL, _("Mark as _Unread"), accel, GDK_KEY_u,
                  GDK_CONTROL_MASK, G_CALLBACK(on_toggle_unread), mw);
    /* «Suprimir» se atiende en la lista, no como atajo global: si no,
     * borraría mensajes al usar Supr en un campo de texto */
    add_menu_item(m, GTK_STOCK_DELETE, _("_Delete (Del)"), accel, 0, 0,
                  G_CALLBACK(on_delete), mw);
    top = gtk_menu_item_new_with_mnemonic(_("_Message"));
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);

    m = gtk_menu_new();
    mw->mi_preview = gtk_check_menu_item_new_with_mnemonic(_("Message _Preview"));
    gtk_widget_add_accelerator(mw->mi_preview, "activate", accel, GDK_KEY_F8, 0,
                               GTK_ACCEL_VISIBLE);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), mw->mi_preview);
    mw->mi_thumbs = gtk_check_menu_item_new_with_mnemonic(_("_Thumbnails of Attached Images"));
    gtk_menu_shell_append(GTK_MENU_SHELL(m), mw->mi_thumbs);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), tbstyle_menu_item(accel));   /* Ctrl+Alt+H */
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    {
        GSList *grp = NULL;
        const char *names[2] = { _("_Classic Layout (list on top, message below)"),
                                 _("_3-Column Layout") };
        int i;
        for (i = 0; i < 2; i++) {
            mw->mi_layout[i] = gtk_radio_menu_item_new_with_mnemonic(grp, names[i]);
            grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(mw->mi_layout[i]));
            g_object_set_data(G_OBJECT(mw->mi_layout[i]), "layout", GINT_TO_POINTER(i));
            gtk_menu_shell_append(GTK_MENU_SHELL(m), mw->mi_layout[i]);
        }
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_REFRESH, _("_Reload Folder"), accel, GDK_KEY_F5,
                  0, G_CALLBACK(on_reload), mw);
    top = gtk_menu_item_new_with_mnemonic(_("_View"));
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);

    m = gtk_menu_new();
    add_menu_item(m, GTK_STOCK_ABOUT, _("_About"), accel, 0, 0,
                  G_CALLBACK(on_about), mw);
    top = gtk_menu_item_new_with_mnemonic(_("_Help"));
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);
    return bar;
}

/* Botón con ícono del tema (si lo tiene) o uno de GTK */
static GtkToolItem *
tool_button(GtkWidget *tb, const char *icon, const char *stock, const char *label,
            const char *tip, GCallback cb, MainWin *mw)
{
    GtkToolItem *it;
    if (icon && gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), icon)) {
        it = gtk_tool_button_new(NULL, label);
        gtk_tool_button_set_icon_name(GTK_TOOL_BUTTON(it), icon);
    } else {
        it = gtk_tool_button_new_from_stock(stock);
        gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), label);
    }
    if (tip)
        gtk_widget_set_tooltip_text(GTK_WIDGET(it), tip);
    gtk_tool_item_set_is_important(it, TRUE);   /* con texto también en BOTH_HORIZ */
    g_signal_connect(it, "clicked", cb, mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), it, -1);
    return it;
}

static GtkWidget *
build_toolbar(MainWin *mw)
{
    GtkWidget *tb = gtk_toolbar_new();

    tool_button(tb, "mail-send-receive", GTK_STOCK_REFRESH, _("Get Mail"),
                _("Check for new mail (F5)"), G_CALLBACK(on_reload), mw);
    tool_button(tb, "mail-message-new", GTK_STOCK_EDIT, _("Write"),
                _("Write a new message (Ctrl+N)"), G_CALLBACK(on_compose), mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    tool_button(tb, "mail-reply-sender", GTK_STOCK_UNDO, _("Reply"),
                _("Reply to the sender (Ctrl+R)"), G_CALLBACK(on_reply), mw);
    tool_button(tb, "mail-reply-all", GTK_STOCK_UNDO, _("Reply All"),
                _("Reply to the sender and all recipients (Ctrl+Shift+R)"),
                G_CALLBACK(on_reply_all), mw);
    tool_button(tb, "mail-forward", GTK_STOCK_REDO, _("Forward"),
                _("Forward the message (Ctrl+L)"), G_CALLBACK(on_forward), mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    tool_button(tb, "edit-delete", GTK_STOCK_DELETE, _("Delete"),
                _("Move to the Trash (Del)"), G_CALLBACK(on_delete), mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    {
        GtkToolItem *ab = tool_button(tb, NULL, GTK_STOCK_INDEX, _("Contacts"),
                                      _("Address book: contacts and groups (Ctrl+Shift+B)"),
                                      G_CALLBACK(on_addrbook), mw);
        gtk_tool_button_set_icon_widget(GTK_TOOL_BUTTON(ab),
            gtk_image_new_from_pixbuf(gdk_pixbuf_scale_simple(icon_get(ICON_CONTACT), 24, 24,
                                                              GDK_INTERP_NEAREST)));
    }
    tool_button(tb, NULL, GTK_STOCK_PREFERENCES, _("Accounts"),
                _("Add, edit or delete email accounts"), G_CALLBACK(on_accounts), mw);
    tbstyle_add(tb);   /* normal o compacta (Ver → Barra de herramientas compacta) */
    return tb;
}

static GtkWidget *
build_folder_view(MainWin *mw)
{
    GtkTreeViewColumn *col;
    GtkCellRenderer   *r;
    GtkWidget         *sw;

    mw->folders = gtk_tree_store_new(F_N, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    mw->folder_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(mw->folders));
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(col, _("Folders"));
    r = gtk_cell_renderer_pixbuf_new();
    gtk_tree_view_column_pack_start(col, r, FALSE);
    gtk_tree_view_column_add_attribute(col, r, "stock-id", F_ICON);
    r = gtk_cell_renderer_text_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_add_attribute(col, r, "markup", F_NAME);
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->folder_view), col);
    /* sin flechitas: cada nivel se corre 12 px, así el árbol queda angosto
     * (con flechas GTK deja ~20 px por nivel). Doble clic abre o cierra. */
    gtk_tree_view_set_show_expanders(GTK_TREE_VIEW(mw->folder_view), FALSE);
    gtk_tree_view_set_level_indentation(GTK_TREE_VIEW(mw->folder_view), 12);
    g_signal_connect(mw->folder_view, "row-activated", G_CALLBACK(on_folder_activated), mw);
    gtk_drag_dest_set(mw->folder_view, 0, msg_targets, G_N_ELEMENTS(msg_targets),
                      GDK_ACTION_MOVE | GDK_ACTION_COPY);
    g_signal_connect(mw->folder_view, "drag-motion", G_CALLBACK(on_folder_drag_motion), mw);
    g_signal_connect(mw->folder_view, "drag-leave", G_CALLBACK(on_folder_drag_leave), mw);
    g_signal_connect(mw->folder_view, "drag-drop", G_CALLBACK(on_folder_drag_drop), mw);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->folder_view)),
                     "changed", G_CALLBACK(on_folder_changed), mw);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), mw->folder_view);
    return sw;
}

static GtkTreeViewColumn *
add_text_col(GtkWidget *tv, const char *title, int col_text, int sort_col,
             gboolean expand, int width)
{
    GtkCellRenderer   *r = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *col;

    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    /* los no leídos (IMAP) van en negrita */
    col = gtk_tree_view_column_new_with_attributes(title, r, "text", col_text,
                                                   "weight", L_WEIGHT,
                                                   "cell-background", L_BG, NULL);
    gtk_tree_view_column_set_resizable(col, TRUE);
    gtk_tree_view_column_set_sort_column_id(col, sort_col);
    gtk_tree_view_column_set_expand(col, expand);
    if (width > 0) {
        gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
        gtk_tree_view_column_set_fixed_width(col, width);
    }
    gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
    return col;
}

static void
compact_cell(GtkTreeViewColumn *c, GtkCellRenderer *r, GtkTreeModel *m,
             GtkTreeIter *it, gpointer data)
{
    char    *from, *subj, *date, *markup;
    gboolean unread;

    gtk_tree_model_get(m, it, L_FROM, &from, L_SUBJECT, &subj, L_DATESTR, &date,
                       L_UNREAD, &unread, -1);
    markup = g_markup_printf_escaped(unread ? "<b>%s</b>  <small>%s</small>\n<b>%s</b>"
                                            : "<b>%s</b>  <small>%s</small>\n%s",
                                     from ? from : "", date ? date : "", subj ? subj : "");
    g_object_set(r, "markup", markup, NULL);
    {
        char *bg;
        gtk_tree_model_get(m, it, L_BG, &bg, -1);
        g_object_set(r, "cell-background", bg, NULL);
        g_free(bg);
    }
    g_free(markup); g_free(from); g_free(subj); g_free(date);
}

static void
set_bg(GtkCellRenderer *r, GtkTreeModel *m, GtkTreeIter *it)
{
    char *bg;
    gtk_tree_model_get(m, it, L_BG, &bg, -1);
    g_object_set(r, "cell-background", bg, NULL);
    g_free(bg);
}

static void
flag_cell(GtkTreeViewColumn *c, GtkCellRenderer *r, GtkTreeModel *m, GtkTreeIter *it,
          gpointer data)
{
    gboolean on;
    gtk_tree_model_get(m, it, L_FLAGGED, &on, -1);
    /* gris clarito cuando no está marcado: muestra que ahí se puede hacer clic */
    g_object_set(r, "markup", on ? "<span foreground='#C81E1E' weight='bold'>!</span>"
                                 : "<span foreground='#D0D0D0'>!</span>", NULL);
    set_bg(r, m, it);
}

static void
icon_cell(GtkTreeViewColumn *c, GtkCellRenderer *r, GtkTreeModel *m, GtkTreeIter *it,
          gpointer data)
{
    int        col = GPOINTER_TO_INT(data), v;
    GdkPixbuf *pb = NULL;
    gtk_tree_model_get(m, it, col, &v, -1);
    if (col == L_NATT && v > 0)
        pb = icon_get(ICON_ATTACH);
    else if (col == L_CRYPTOK && v != CRYPTO_NONE)
        pb = icon_get((v == CRYPTO_ENCRYPTED || v == CRYPTO_INLINE_ENCRYPTED) ? ICON_LOCK
                                                                              : ICON_SEAL);
    g_object_set(r, "pixbuf", pb, NULL);
    set_bg(r, m, it);
}

static GtkWidget *
header_label(const char *markup, const char *tip)
{
    GtkWidget *l = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(l), markup);
    gtk_widget_set_tooltip_text(l, tip);
    gtk_widget_show(l);
    return l;
}

static GtkWidget *
header_pixbuf(IconKind k, const char *tip)
{
    GtkWidget *img = gtk_image_new_from_pixbuf(icon_get(k));
    gtk_widget_set_tooltip_text(img, tip);
    gtk_widget_show(img);
    return img;
}

static GtkWidget *
build_message_list(MainWin *mw)
{
    GtkTreeViewColumn *col;
    GtkCellRenderer   *r;
    GtkWidget         *sw;

    mw->list = gtk_list_store_new(L_N, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                  G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT64,
                                  G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT64,
                                  G_TYPE_INT, G_TYPE_INT,
                                  G_TYPE_UINT, G_TYPE_BOOLEAN, G_TYPE_INT,
                                  G_TYPE_BOOLEAN, G_TYPE_STRING);
    gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(mw->list), L_FROM,
                                    sort_collate, GINT_TO_POINTER(L_FROM), NULL);
    gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(mw->list), L_SUBJECT,
                                    sort_collate, GINT_TO_POINTER(L_SUBJECT), NULL);
    load_sort(mw);
    g_signal_connect(mw->list, "sort-column-changed", G_CALLBACK(on_sort_changed), mw);
    mw->list_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(mw->list));
    gtk_tree_view_set_rules_hint(GTK_TREE_VIEW(mw->list_view), TRUE);
    gtk_tree_view_set_search_column(GTK_TREE_VIEW(mw->list_view), L_SUBJECT);

    /* «!»: importante. Clic para marcar o desmarcar */
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "xalign", 0.5, NULL);
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_set_cell_data_func(col, r, flag_cell, NULL, NULL);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, 32);
    gtk_tree_view_column_set_sort_column_id(col, L_FLAGGED);
    gtk_tree_view_column_set_widget(col, header_label("<span foreground='#C81E1E' "
                                                      "weight='bold'>!</span>",
                                                      _("Important: click a row to mark it")));
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->list_view), col);
    mw->col_flag = col;

    r = gtk_cell_renderer_pixbuf_new();
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_set_cell_data_func(col, r, icon_cell, GINT_TO_POINTER(L_NATT), NULL);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, 34);
    gtk_tree_view_column_set_sort_column_id(col, L_NATT);
    gtk_tree_view_column_set_widget(col, header_pixbuf(ICON_ATTACH, _("Sort by attachments")));
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->list_view), col);

    r = gtk_cell_renderer_pixbuf_new();
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_set_cell_data_func(col, r, icon_cell, GINT_TO_POINTER(L_CRYPTOK), NULL);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, 34);
    gtk_tree_view_column_set_sort_column_id(col, L_CRYPTOK);
    gtk_tree_view_column_set_widget(col, header_pixbuf(ICON_LOCK,
                                                       _("Sort by signature/encryption")));
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->list_view), col);

    mw->col_wide[0] = add_text_col(mw->list_view, _("From"), L_FROM, L_FROM, FALSE, 200);
    mw->col_wide[1] = add_text_col(mw->list_view, _("Subject"), L_SUBJECT, L_SUBJECT, TRUE, -1);
    mw->col_wide[2] = add_text_col(mw->list_view, _("Date"), L_DATESTR, L_DATE, FALSE, 130);
    col = add_text_col(mw->list_view, _("Size"), L_SIZESTR, L_SIZE, FALSE, 75);
    mw->col_wide[3] = col;

    /* columna compacta: «remitente · fecha» arriba, asunto abajo */
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(col, _("Messages"));
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_set_cell_data_func(col, r, compact_cell, NULL, NULL);
    gtk_tree_view_column_set_expand(col, TRUE);
    gtk_tree_view_column_set_sort_column_id(col, L_DATE);
    gtk_tree_view_column_set_visible(col, FALSE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->list_view), col);
    mw->col_compact = col;
    col = mw->col_wide[3];
    {
        GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(col));
        g_object_set(cells->data, "xalign", 1.0, NULL);
        g_list_free(cells);
    }

    gtk_tree_selection_set_mode(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                                GTK_SELECTION_MULTIPLE);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                     "changed", G_CALLBACK(on_message_changed), mw);
    g_signal_connect(mw->list_view, "row-activated", G_CALLBACK(on_message_activated), mw);
    /* arrastrar a una carpeta (antes que el clic propio: así ve el botón) */
    gtk_drag_source_set(mw->list_view, GDK_BUTTON1_MASK, msg_targets,
                        G_N_ELEMENTS(msg_targets), GDK_ACTION_MOVE | GDK_ACTION_COPY);
    g_signal_connect(mw->list_view, "drag-begin", G_CALLBACK(on_drag_begin), mw);
    g_signal_connect(mw->list_view, "drag-data-get", G_CALLBACK(on_drag_get), mw);
    g_signal_connect(mw->list_view, "button-press-event", G_CALLBACK(on_list_button), mw);
    g_signal_connect(mw->list_view, "button-release-event", G_CALLBACK(on_list_release), mw);
    g_signal_connect(mw->list_view, "key-press-event", G_CALLBACK(on_list_key), mw);
    gtk_widget_set_tooltip_text(mw->list_view, NULL);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), mw->list_view);
    return sw;
}

/* ---------- con conexión / sin conexión ---------- */

static void
update_net_icon(MainWin *mw)
{
    gtk_image_set_from_pixbuf(GTK_IMAGE(mw->net_img),
                              icon_get(mw->offline ? ICON_OFFLINE : ICON_ONLINE));
    gtk_widget_set_tooltip_text(mw->net_btn,
        mw->offline ? _("Working offline: click to connect")
                    : _("Working online: click to work offline"));
}

static void
set_offline(MainWin *mw, gboolean offline)
{
    GPtrArray *arr = accounts_get();
    guint      i;

    mw->offline = offline;
    conf_set_int("general", "sin_conexion", offline);
    update_net_icon(mw);
    if (offline) {
        for (i = 0; i < arr->len; i++)
            mailsync_stop(((Account *) arr->pdata[i])->id);
        set_status(mw, _("Working offline: you can read what is already downloaded"));
    } else {
        set_status(mw, _("Connecting…"));
        mainwin_start_sync(mw);
        if (mw->imap_acc)
            mailsync_sync_folder(mw->imap_acc, mw->imap_folder);
    }
}

static gboolean
on_net_clicked(GtkWidget *w, GdkEventButton *ev, MainWin *mw)
{
    if (ev->button == 1)
        set_offline(mw, !mw->offline);
    return TRUE;
}

MainWin *
mainwin_new(void)
{
    MainWin       *mw = g_new0(MainWin, 1);
    GtkAccelGroup *accel = gtk_accel_group_new();
    GtkWidget     *vbox, *hpaned, *frame;

    mw->session_pw = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    mailsync_init(on_sync_event, mw);
    mw->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(mw->window), "PelicanMail");
    gtk_window_set_default_size(GTK_WINDOW(mw->window), 1000, 700);
    gtk_window_add_accel_group(GTK_WINDOW(mw->window), accel);
    g_signal_connect(mw->window, "destroy", G_CALLBACK(on_quit), mw);

    vbox = gtk_vbox_new(FALSE, 0);
    gtk_container_add(GTK_CONTAINER(mw->window), vbox);
    gtk_box_pack_start(GTK_BOX(vbox), build_menubar(mw, accel), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), build_toolbar(mw), FALSE, FALSE, 0);

    hpaned = gtk_hpaned_new();
    mw->hpaned = hpaned;
    gtk_container_set_border_width(GTK_CONTAINER(hpaned), 3);
    gtk_box_pack_start(GTK_BOX(vbox), hpaned, TRUE, TRUE, 0);
    gtk_paned_pack1(GTK_PANED(hpaned), build_folder_view(mw), FALSE, FALSE);
    gtk_paned_set_position(GTK_PANED(hpaned), 200);

    {
        /* filtro arriba de la lista */
        GtkWidget *vb = gtk_vbox_new(FALSE, 0);
        gtk_box_pack_start(GTK_BOX(vb), build_filter_bar(mw), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(vb), build_message_list(mw), TRUE, TRUE, 0);
        mw->list_box = vb;
    }
    mw->mv = msgview_new();
    frame = gtk_frame_new(NULL);
    gtk_frame_set_shadow_type(GTK_FRAME(frame), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(frame), msgview_widget(mw->mv));
    mw->preview = frame;

    mw->status = gtk_statusbar_new();
    gtk_box_pack_start(GTK_BOX(vbox), mw->status, FALSE, FALSE, 0);
    /* cable conectado/desconectado: clic para cambiar */
    mw->net_btn = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(mw->net_btn), FALSE);
    mw->net_img = gtk_image_new();
    gtk_misc_set_padding(GTK_MISC(mw->net_img), 4, 0);
    gtk_container_add(GTK_CONTAINER(mw->net_btn), mw->net_img);
    g_signal_connect(mw->net_btn, "button-press-event", G_CALLBACK(on_net_clicked), mw);
    gtk_box_pack_end(GTK_BOX(mw->status), mw->net_btn, FALSE, FALSE, 0);
    mw->offline = conf_get_int("general", "sin_conexion", 0) != 0;
    update_net_icon(mw);
    compose_set_password_func(compose_password, mw);
    addrbook_init();
    addrbook_set_write_func(addrbook_write, mw);

    gtk_widget_show_all(mw->window);

    /* diseño guardado */
    mw->layout = conf_get_int("diseno", "disposicion", LAYOUT_CLASSIC) == LAYOUT_COLUMNS
                 ? LAYOUT_COLUMNS : LAYOUT_CLASSIC;
    mw->show_preview = conf_get_int("diseno", "vista_previa", 1) != 0;
    mw->show_thumbs = conf_get_int("diseno", "miniaturas", 0) != 0;
    msgview_set_thumbnails(mw->mv, mw->show_thumbs);
    gtk_widget_show_all(mw->preview);
    msgview_clear(mw->mv);
    apply_layout(mw);
    mw->syncing_menu = TRUE;
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mw->mi_preview), mw->show_preview);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mw->mi_layout[mw->layout]), TRUE);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mw->mi_thumbs), mw->show_thumbs);
    mw->syncing_menu = FALSE;
    g_signal_connect(mw->mi_thumbs, "toggled", G_CALLBACK(on_toggle_thumbs), mw);
    g_signal_connect(mw->mi_preview, "toggled", G_CALLBACK(on_toggle_preview), mw);
    g_signal_connect(mw->mi_layout[0], "toggled", G_CALLBACK(on_layout), mw);
    g_signal_connect(mw->mi_layout[1], "toggled", G_CALLBACK(on_layout), mw);
    set_status(mw, _("Ready. Open a mail folder (Maildir or .eml) with File → Open Folder."));
    return mw;
}
