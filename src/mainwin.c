/* mainwin.c - ventana principal: carpetas | lista / vista previa
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include <gdk/gdkkeysyms.h>
#include <gdk/gdkx.h>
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
#include "summary.h"
#include "msglist.h"
#include "prefs.h"
#include "bodyview.h"
#include "netlog.h"
#include "logwin.h"
#include "backup.h"
#ifdef __GLIBC__
#include <malloc.h>
#endif

#define PELICANMAIL_VERSION "0.3.0"
#define LOAD_BATCH 40
#define ACCOUNT_PREFIX "cuenta:"   /* F_PATH de las filas de cuentas */
#define IMAP_PREFIX    "imap:"     /* F_PATH de carpetas IMAP: imap:<cuenta>\n<carpeta> */
#define COMBINED_KEY   "combinada:"   /* F_PATH de la Entrada combinada */
#define POLL_SECONDS   300         /* revisar correo nuevo cada 5 minutos */

enum { F_NAME, F_PATH, F_ICON, F_N };

enum { FILTER_SUBJECT = 1, FILTER_FROM = 2, FILTER_TO = 4, FILTER_BODY = 8 };
#define FILTER_DEFAULT (FILTER_SUBJECT | FILTER_FROM | FILTER_TO)

struct _MainWin {
    GtkWidget    *window;
    GtkWidget    *folder_view, *list_view, *status;
    GtkCellRenderer *folder_cells[2];   /* ícono y nombre (densidad) */
    gboolean      folds_restoring;
    GHashTable   *folded;         /* claves de las ramas plegadas */
    GtkTreeStore *folders;
    MsgList      *list;
    Summary      *sum;            /* índice de la carpeta mostrada */
    MsgView      *mv;
    char         *root;
    char         *current_path;   /* mensaje mostrado */
    /* carga del índice (en un hilo) */
    guint         load_gen;       /* descarta resultados de cargas viejas */
    gboolean      loading;
    gboolean      reload_pending; /* la cuenta cambió la carpeta mientras se cargaba */
    gboolean      status_progress; /* la barra de estado muestra el avance de una carga */
    GCancellable *load_cancel, *body_cancel;
    GHashTable   *body_hits;      /* filas cuyo contenido coincide (local) */
    /* Mensajes movidos o borrados que el índice todavía tiene (el servidor
     * aún no lo confirmó): no se muestran aunque se rearme la lista, por
     * ejemplo al limpiar el filtro. Clave de row_key -> vencimiento. */
    GHashTable   *gone;
    /* arrastrar al árbol: desplazamiento en los bordes y abrir al esperar */
    guint         drag_scroll_id, drag_expand_id;
    int           drag_scroll_speed;   /* píxeles por paso; <0 sube */
    GtkTreePath  *drag_expand_path;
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
    GtkTreeViewColumn *col_replied;   /* flecha: respondido */
    GtkTreeViewColumn *col_account;   /* cuenta (Entrada combinada) */
    GtkTreeViewColumn *col_crypto_hdr;
    gboolean           combined;      /* se muestra la Entrada combinada */
    gboolean           combined_ui;   /* sincronizando menú y botón */
    GtkWidget         *mi_combined;
    GtkWidget         *mi_plain;
    GtkToolItem       *tb_combined;
    gboolean           restoring_cols;
    guint              n_list_cols;
    gboolean      drag_pending;       /* clic sobre una selección múltiple */
    /* filtro de la lista */
    GtkWidget    *filter_entry;
    char         *filter_text;        /* ya en minúsculas (casefold), o NULL */
    guint         filter_fields;      /* FILTER_SUBJECT | FILTER_FROM | ... */
    GHashTable   *filter_uids;        /* IMAP: UIDs que coinciden en el contenido */
    gboolean      filter_waiting;     /* esperando la búsqueda del servidor */
    guint         filter_timer;
    char         *filter_raw;         /* tal como se escribió (para el servidor) */
    ComposeMode   pending_compose;    /* responder/reenviar al llegar pending_uid */
    gboolean      syncing_menu;
    /* IMAP */
    char         *current_key;    /* fila del árbol mostrada */
    char         *imap_acc, *imap_folder;   /* carpeta IMAP mostrada */
    guint32       pending_uid;    /* mensaje que se está bajando para mostrar */
    guint32       reselect_uid;   /* reseleccionar tras recargar la lista */
    GHashTable   *session_pw;     /* cuenta -> contraseña escrita en esta sesión */
    guint         poll_id;
    gboolean      dialog_open;    /* hay un diálogo de error de cuenta abierto */
    gboolean      offline;        /* trabajar sin conexión */
    GtkWidget    *net_btn, *net_img;
    /* «Recibir»: barra de avance cuenta por cuenta */
    GtkWidget    *prog;
    GHashTable   *check_left;     /* cuenta -> avance en milésimos (las que faltan) */
    guint         check_total, check_done, check_errors;
    guint         check_watchdog, check_hide;
    guint         sync_hide;      /* oculta la barra al terminar una carpeta */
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
static void     open_message_window_in(MainWin *mw, const char *path, const char *acc,
                                       const char *folder, guint32 uid);
static GdkPixbuf *folder_icon(const char *name, const char *special, gboolean top);
static void     restore_folds(MainWin *mw);
static void     apply_folder_density(MainWin *mw);
static void     on_folder_fold(GtkTreeView *tv, GtkTreeIter *it, GtkTreePath *p, MainWin *mw);
static gboolean on_folder_press(GtkWidget *tv, GdkEventButton *ev, MainWin *mw);
static int      conf_get_int(const char *group, const char *key, int def);
static void     conf_set_int(const char *group, const char *key, int v);
static char    *conf_get_str(const char *group, const char *key);
static void     conf_set_str(const char *group, const char *key, const char *v);
static void     on_message_changed(GtkTreeSelection *sel, MainWin *mw);
static guint32  selected_uid(MainWin *mw);
static void     load_imap_list(MainWin *mw, guint32 keep_uid, gboolean keep_scroll);
static void     load_combined(MainWin *mw, gboolean keep_scroll);
static void     update_account_col(MainWin *mw);
static gboolean scope_row(MainWin *mw, GtkTreeIter *it);
static gboolean scope_selected(MainWin *mw);
static void     scope_pop(MainWin *mw, gboolean pushed);
static void     start_compose_in(MainWin *mw, ComposeMode mode);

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
    /* Maildir++: «.Nombre»; sin los signos del principio, como en IMAP */
    const char *x = *(char * const *) a, *y = *(char * const *) b;
    char       *kx = mailsync_folder_sort_key(x[0] == '.' ? x + 1 : x);
    char       *ky = mailsync_folder_sort_key(y[0] == '.' ? y + 1 : y);
    int         r = strcmp(kx, ky);
    g_free(kx);
    g_free(ky);
    return r ? r : strcmp(x, y);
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
                           F_ICON, folder_icon(shown, NULL, depth == 0), -1);
        g_free(esc);
        add_subfolders(mw, &it, full, depth + 1);
        g_free(full);
    }
    g_ptr_array_free(names, TRUE);
}

/* Ícono de una carpeta: por la marca que da el servidor (SPECIAL-USE) o,
 * en el primer nivel, por el nombre, como Sylpheed. Las del usuario (y las
 * que se llaman igual pero están dentro de otra) llevan la carpeta azul. */
static GdkPixbuf *
folder_icon(const char *name, const char *special, gboolean top)
{
    static const struct { const char *n; IconKind k; } names[] = {
        { "inbox", ICON_INBOX }, { "entrada", ICON_INBOX },
        { "sent", ICON_SENT }, { "sent items", ICON_SENT }, { "sent messages", ICON_SENT },
        { "sent mail", ICON_SENT }, { "enviados", ICON_SENT },
        { "elementos enviados", ICON_SENT },
        { "drafts", ICON_DRAFTS }, { "draft", ICON_DRAFTS }, { "borradores", ICON_DRAFTS },
        { "queue", ICON_QUEUE }, { "outbox", ICON_QUEUE }, { "cola", ICON_QUEUE },
        { "bandeja de salida", ICON_QUEUE },
        { "trash", ICON_TRASH }, { "deleted items", ICON_TRASH },
        { "deleted messages", ICON_TRASH }, { "papelera", ICON_TRASH },
        { "junk", ICON_JUNK }, { "junk e-mail", ICON_JUNK }, { "junk email", ICON_JUNK },
        { "spam", ICON_JUNK }, { "correo no deseado", ICON_JUNK }, { "bulk mail", ICON_JUNK },
    };
    guint i;

    if (special) {
        if (!strcmp(special, "\\Sent"))
            return icon_get(ICON_SENT);
        if (!strcmp(special, "\\Drafts"))
            return icon_get(ICON_DRAFTS);
        if (!strcmp(special, "\\Trash"))
            return icon_get(ICON_TRASH);
        if (!strcmp(special, "\\Junk"))
            return icon_get(ICON_JUNK);
    }
    for (i = 0; top && name && i < G_N_ELEMENTS(names); i++)
        if (!g_ascii_strcasecmp(name, names[i].n))
            return icon_get(names[i].k);
    return icon_get(ICON_FOLDER);
}

/* Las cuentas van arriba del árbol; sus carpetas llegan con IMAP/POP3 */
static void
add_account_rows(MainWin *mw)
{
    GPtrArray *arr = accounts_get();
    guint      i;

    if (arr->len && conf_get_int("vista", "entrada_combinada", 0)) {
        GtkTreeIter it;
        char       *lbl = g_markup_printf_escaped("<b>%s</b>", _("All Inboxes"));
        gtk_tree_store_append(mw->folders, &it, NULL);
        gtk_tree_store_set(mw->folders, &it, F_NAME, lbl, F_PATH, COMBINED_KEY,
                           F_ICON, icon_get(ICON_INBOX), -1);
        g_free(lbl);
    }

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
        /* las que PelicanMail usa de verdad llevan el ícono, estén donde estén */
        char       *used[3] = { mailsync_special_folder(a->id, "\\Sent"),
                                mailsync_special_folder(a->id, "\\Drafts"),
                                mailsync_special_folder(a->id, "\\Trash") };
        static const char *used_kind[3] = { "\\Sent", "\\Drafts", "\\Trash" };

        gtk_tree_store_append(mw->folders, &it, NULL);
        gtk_tree_store_set(mw->folders, &it, F_NAME, label, F_PATH, key,
                           F_ICON, icon_get(ICON_ACCOUNT), -1);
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
            const char  *sp = f->special;
            GdkPixbuf   *icon;
            int          q;
            for (q = 0; q < 3 && !sp; q++)
                if (used[q] && !strcmp(used[q], f->raw))
                    sp = used_kind[q];
            icon = !g_ascii_strcasecmp(f->raw, "INBOX") ? icon_get(ICON_INBOX)
                 : folder_icon(f->name, sp, f->parent == NULL);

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
        g_free(used[0]); g_free(used[1]); g_free(used[2]);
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
        restore_folds(mw);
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
        GdkPixbuf *disk = gtk_widget_render_icon(mw->folder_view, GTK_STOCK_HARDDISK,
                                                 GTK_ICON_SIZE_MENU, NULL);
        gtk_tree_store_set(mw->folders, &it, F_NAME, esc, F_PATH, dir, F_ICON, disk, -1);
        if (disk)
            g_object_unref(disk);
        g_free(esc);
    }
    g_free(base);
    add_subfolders(mw, &it, dir, 0);

    restore_folds(mw);
    if (mw->current_key) {          /* se estaba mirando algo: mantenerlo */
        reselect_current(mw);
    } else {
        p = gtk_tree_model_get_path(GTK_TREE_MODEL(mw->folders), &it);
        gtk_tree_view_set_cursor(GTK_TREE_VIEW(mw->folder_view), p, NULL, FALSE);
        gtk_tree_path_free(p);
    }
}

/* ---------- lista de mensajes (carga incremental) ---------- */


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

/* Coincide sin mirar el contenido */
static gboolean
filter_matches_hdr(MainWin *mw, const MsgRow *r)
{
    const char *t = mw->filter_text;
    guint       f = mw->filter_fields;

    if (!t)
        return TRUE;
    if ((f & FILTER_SUBJECT) && has_text(r->subject, t))
        return TRUE;
    if ((f & FILTER_FROM) && (has_text(r->from, t) || has_text(r->from_email, t)))
        return TRUE;
    if ((f & FILTER_TO) && has_text(r->to, t))
        return TRUE;
    if ((f & FILTER_BODY) && mw->imap_acc && mw->filter_uids &&
        g_hash_table_contains(mw->filter_uids, GUINT_TO_POINTER(r->uid)))
        return TRUE;   /* en IMAP el contenido lo buscó el servidor */
    return FALSE;
}

/* ---------- búsqueda en el contenido de carpetas locales (en un hilo) ---------- */

typedef struct {
    MainWin      *mw;
    guint         gen;
    Summary      *sum;
    GArray       *cand;      /* guint: filas por revisar */
    char         *needle;
    GCancellable *cancel;
    GHashTable   *hits;      /* fila -> */
    guint         done;
} BodyJob;

typedef struct {
    MainWin *mw;
    guint    gen, done, total, hits;
    gboolean body;
} Progress;

static gboolean
progress_idle(gpointer data)
{
    Progress *p = data;
    /* puede llegar después de terminar: entonces ya no vale */
    if (p->gen == p->mw->load_gen && (p->body ? p->mw->body_cancel != NULL : p->mw->loading)) {
        if (p->body)
            set_status(p->mw, _("Filtering… %u of %u (%u match)"), p->done, p->total, p->hits);
        else
            set_status(p->mw, _("Reading messages… %u of %u"), p->done, p->total);
        p->mw->status_progress = TRUE;
    }
    g_free(p);
    return FALSE;
}

static void refresh_view(MainWin *mw, gboolean keep_scroll);
static void drag_stop_timers(MainWin *mw);
static void on_export_all(GtkWidget *w, MainWin *mw);
static void on_import(GtkWidget *w, MainWin *mw);
static char *folder_label_imap(const char *folder);
static gboolean split_imap_key(const char *key, char **acc, char **folder);
static void on_menu_new_folder(GtkWidget *w, MainWin *mw);
static gboolean confirm(MainWin *mw, const char *primary, const char *secondary, const char *ok_label);
static GHashTable *gone_begin(MainWin *mw);
static gboolean gone_row(MainWin *mw, GHashTable *seen, const MsgRow *r);
static void gone_end(MainWin *mw, GHashTable *seen);
static void filter_paint(MainWin *mw);

static gboolean
body_done(gpointer data)
{
    BodyJob *j = data;
    if (j->gen == j->mw->load_gen && !g_cancellable_is_cancelled(j->cancel)) {
        g_clear_pointer(&j->mw->body_hits, g_hash_table_destroy);
        j->mw->body_hits = j->hits;
        j->hits = NULL;
        g_clear_object(&j->mw->body_cancel);
        refresh_view(j->mw, FALSE);
    }
    if (j->hits)
        g_hash_table_destroy(j->hits);
    summary_unref(j->sum);
    g_array_free(j->cand, TRUE);
    g_object_unref(j->cancel);
    g_free(j->needle);
    g_free(j);
    return FALSE;
}

static gpointer
body_thread(gpointer data)
{
    BodyJob *j = data;
    guint    i;
    for (i = 0; i < j->cand->len && !g_cancellable_is_cancelled(j->cancel); i++) {
        guint   k = g_array_index(j->cand, guint, i);
        MsgRow *r = &g_array_index(j->sum->rows, MsgRow, k);
        char   *p = summary_row_path(j->sum, r);
        if (body_has_text(p, j->needle))
            g_hash_table_add(j->hits, GUINT_TO_POINTER(k));
        g_free(p);
        if (i % 100 == 0) {
            Progress *pr = g_new0(Progress, 1);
            pr->mw = j->mw; pr->gen = j->gen; pr->body = TRUE;
            pr->done = i; pr->total = j->cand->len;
            pr->hits = g_hash_table_size(j->hits);
            g_idle_add(progress_idle, pr);
        }
    }
    g_idle_add(body_done, j);
    return NULL;
}

static void
start_body_search(MainWin *mw, GArray *cand)
{
    BodyJob *j = g_new0(BodyJob, 1);
    if (mw->body_cancel)
        g_cancellable_cancel(mw->body_cancel);
    g_clear_object(&mw->body_cancel);
    mw->body_cancel = g_cancellable_new();
    j->mw = mw;
    j->gen = mw->load_gen;
    j->sum = summary_ref(mw->sum);
    j->cand = cand;
    j->needle = g_strdup(mw->filter_text);
    j->cancel = g_object_ref(mw->body_cancel);
    j->hits = g_hash_table_new(g_direct_hash, g_direct_equal);
    g_thread_unref(g_thread_new("contenido", body_thread, j));
}

/* ---------- mostrar el índice en la lista ---------- */

static void
select_uid_or_path(MainWin *mw, guint32 uid, const char *path)
{
    GtkTreeModel *m = GTK_TREE_MODEL(mw->list);
    GtkTreeIter   it;
    gboolean      found = FALSE;

    if (uid)
        found = msg_list_find_uid(mw->list, uid, &it);
    else if (path) {
        gboolean valid = gtk_tree_model_get_iter_first(m, &it);
        while (valid && !found) {
            char *p;
            gtk_tree_model_get(m, &it, L_PATH, &p, -1);
            found = !g_strcmp0(p, path);
            g_free(p);
            if (!found)
                valid = gtk_tree_model_iter_next(m, &it);
        }
    }
    if (found) {
        char *p;
        gtk_tree_model_get(m, &it, L_PATH, &p, -1);
        g_free(mw->current_path);
        mw->current_path = p;   /* evita volver a cargar la vista */
        gtk_tree_selection_select_iter(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)), &it);
    } else if (mw->current_path) {   /* ya no está (movido, borrado) */
        msgview_clear(mw->mv);
        g_clear_pointer(&mw->current_path, g_free);
    }
}

/* ¿La carpeta mostrada es de lo que uno manda (Enviados, Borradores,
 * Cola)? Ahí el remitente es siempre uno: interesa el destinatario. */
static gboolean
folder_is_outgoing(MainWin *mw)
{
    static const char *specials[] = { "\\Sent", "\\Drafts", NULL };
    static const char *names[] = { "sent", "sent items", "sent messages", "sent mail",
                                   "enviados", "elementos enviados", "drafts", "draft",
                                   "borradores", "queue", "outbox", "cola",
                                   "bandeja de salida", NULL };
    const char *name = NULL;
    char       *tmp = NULL;
    gboolean    r = FALSE;
    int         i;

    if (mw->combined)
        return FALSE;
    if (mw->imap_acc && mw->imap_folder) {
        for (i = 0; specials[i] && !r; i++) {
            char *f = mailsync_special_folder(mw->imap_acc, specials[i]);
            r = f && !strcmp(f, mw->imap_folder);
            g_free(f);
        }
        name = mw->imap_folder;
    } else if (mw->current_key && !g_str_has_prefix(mw->current_key, ACCOUNT_PREFIX)) {
        name = tmp = g_path_get_basename(mw->current_key);
        if (name[0] == '.')
            name++;
    }
    if (!r && name) {   /* último tramo del nombre: «INBOX.Sent», «INBOX/Enviados» */
        const char *last = MAX(strrchr(name, '.'), strrchr(name, '/'));
        if (last && last > name && strcmp(name, ".") != 0)
            name = last + 1;
        for (i = 0; names[i] && !r; i++)
            r = !g_ascii_strcasecmp(name, names[i]);
    }
    g_free(tmp);
    return r;
}

/* Arma la lista con las filas del índice que pasan el filtro. Si hay que
 * buscar en el contenido de una carpeta local, lo hace en un hilo y
 * después vuelve a llamarse. */
static void
refresh_view(MainWin *mw, gboolean keep_scroll)
{
    GtkAdjustment *vadj = gtk_tree_view_get_vadjustment(GTK_TREE_VIEW(mw->list_view));
    gdouble        scroll = gtk_adjustment_get_value(vadj);
    guint32        uid = mw->reselect_uid ? mw->reselect_uid : selected_uid(mw);
    char          *path = (!uid && mw->current_path) ? g_strdup(mw->current_path) : NULL;
    GArray        *idx = g_array_new(FALSE, FALSE, sizeof(guint));
    GArray        *cand = NULL;
    GHashTable    *seen;
    gboolean       body_local = mw->filter_text && (mw->filter_fields & FILTER_BODY) &&
                                !mw->imap_acc;
    guint          i, n = mw->sum ? mw->sum->rows->len : 0;

    mw->reselect_uid = 0;
    if (body_local && !mw->body_hits)
        cand = g_array_new(FALSE, FALSE, sizeof(guint));
    seen = gone_begin(mw);
    for (i = 0; i < n; i++) {
        MsgRow *r = &g_array_index(mw->sum->rows, MsgRow, i);
        if (gone_row(mw, seen, r))
            continue;
        if (filter_matches_hdr(mw, r) ||
            (body_local && mw->body_hits &&
             g_hash_table_contains(mw->body_hits, GUINT_TO_POINTER(i))))
            g_array_append_val(idx, i);
        else if (cand)
            g_array_append_val(cand, i);
    }
    if (mw->sum && !mw->loading)
        gone_end(mw, seen);
    else if (seen)
        g_hash_table_destroy(seen);

    /* sin la vista enganchada: no hay una señal por fila */
    g_signal_handlers_block_by_func(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                                    on_message_changed, mw);
    g_object_ref(mw->list);
    gtk_tree_view_set_model(GTK_TREE_VIEW(mw->list_view), NULL);
    {
        gboolean out = folder_is_outgoing(mw);
        msg_list_set_show_to(mw->list, out);
        gtk_tree_view_column_set_title(mw->col_wide[0], out ? _("To") : _("From"));
    }
    msg_list_set(mw->list, mw->sum, idx);
    gtk_tree_view_set_model(GTK_TREE_VIEW(mw->list_view), GTK_TREE_MODEL(mw->list));
    g_object_unref(mw->list);
    select_uid_or_path(mw, uid, path);
    g_signal_handlers_unblock_by_func(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                                      on_message_changed, mw);
    g_free(path);
    if (keep_scroll)
        gtk_adjustment_set_value(vadj, scroll);
    else
        gtk_adjustment_set_value(vadj, 0);

    if (cand && cand->len) {
        start_body_search(mw, cand);
        filter_paint(mw);
        return;
    }
    if (cand)
        g_array_free(cand, TRUE);
    filter_paint(mw);
    if (!mw->sum || mw->loading)
        return;
    if (mw->filter_text) {
        set_status(mw, ngettext("%u of %u message matches the filter",
                                "%u of %u messages match the filter", n),
                   msg_list_length(mw->list), n);
    } else if (!mw->imap_acc) {
        set_status(mw, n ? ngettext("%d message", "%d messages", n) : _("Empty folder"), n);
    }
}

/* ---------- carga del índice (en un hilo) ---------- */

typedef struct {
    MainWin      *mw;
    guint         gen;
    gboolean      keep_scroll;
    char         *dir, *index;
    char         *acc, *folder;   /* IMAP */
    GPtrArray    *files;          /* SumFile* (archivos sueltos) o NULL */
    GPtrArray    *c_ids, *c_folders, *c_names;   /* Entrada combinada */
    gboolean      check_stat;
    GCancellable *cancel;
    Summary      *result;
} LoadJob;

static void
load_progress(guint done, guint total, gpointer data)
{
    LoadJob  *j = data;
    Progress *p = g_new0(Progress, 1);
    p->mw = j->mw; p->gen = j->gen; p->done = done; p->total = total;
    g_idle_add(progress_idle, p);
}

static gboolean
load_done(gpointer data)
{
    LoadJob *j = data;
    MainWin *mw = j->mw;

    if (j->gen == mw->load_gen && !g_cancellable_is_cancelled(j->cancel)) {
        guint i;
        mw->loading = FALSE;
        if (mw->status_progress) {   /* que no quede «Leyendo mensajes… 3500 de 3504» */
            set_status(mw, "%s", "");
            mw->status_progress = FALSE;
        }
        summary_unref(mw->sum);
        mw->sum = j->result;
        j->result = NULL;
        g_clear_pointer(&mw->body_hits, g_hash_table_destroy);
        for (i = 0; i < mw->sum->rows->len; i++) {
            MsgRow *r = &g_array_index(mw->sum->rows, MsgRow, i);
            if (!mw->imap_acc && !strstr(r->rel, ":2,")) {   /* MH, .eml */
                char *p = summary_row_path(mw->sum, r);
                r->flagged = local_is_flagged(p);
                g_free(p);
            }
            if (r->fresh)   /* recién leído: la libreta aprende la dirección */
                addrbook_learn(r->from_name, r->from_email);
        }
        refresh_view(mw, j->keep_scroll);
        if (mw->reload_pending && (mw->imap_acc || mw->combined)) {
            mw->reload_pending = FALSE;
            if (mw->combined)
                load_combined(mw, TRUE);
            else
                load_imap_list(mw, selected_uid(mw), TRUE);
        }
#ifdef __GLIBC__
        malloc_trim(0);   /* devolver al sistema lo que usó GMime al leer */
#endif
    }
    summary_unref(j->result);
    g_object_unref(j->cancel);
    if (j->files)
        g_ptr_array_free(j->files, TRUE);
    if (j->c_ids) {
        g_ptr_array_free(j->c_ids, TRUE);
        g_ptr_array_free(j->c_folders, TRUE);
        g_ptr_array_free(j->c_names, TRUE);
    }
    g_free(j->dir); g_free(j->index); g_free(j->acc); g_free(j->folder);
    g_free(j);
    return FALSE;
}

/* Archivos de la caché de una carpeta IMAP, con sus marcas */
static GPtrArray *
imap_sum_files(const char *acc, const char *folder, const char *dir)
{
    GPtrArray *entries = mailsync_cached_entries(acc, folder);
    GPtrArray *files = g_ptr_array_new_with_free_func((GDestroyNotify) sum_file_free);
    gsize      n = strlen(dir);
    guint      i;
    for (i = 0; i < entries->len; i++) {
        SyncEntry *e = entries->pdata[i];
        SumFile   *f = g_new0(SumFile, 1);
        f->rel = g_strdup(g_str_has_prefix(e->path, dir) ? e->path + n + 1 : e->path);
        f->uid = e->uid;
        f->unread = !e->seen;
        f->flagged = e->flagged;
        f->answered = e->answered;
        g_ptr_array_add(files, f);
    }
    g_ptr_array_unref(entries);
    return files;
}

static gpointer
load_thread(gpointer data)
{
    LoadJob *j = data;

    if (j->c_ids) {   /* Entrada combinada: un índice por cuenta, juntos */
        GPtrArray *parts = g_ptr_array_new_with_free_func((GDestroyNotify) summary_unref);
        guint      i;
        for (i = 0; i < j->c_ids->len && !g_cancellable_is_cancelled(j->cancel); i++) {
            const char *acc = j->c_ids->pdata[i], *fol = j->c_folders->pdata[i];
            char       *dir = mailsync_cache_dir(acc, fol);
            char       *idx = g_build_filename(dir, ".resumen", NULL);
            GPtrArray  *files = imap_sum_files(acc, fol, dir);
            g_ptr_array_add(parts, summary_load(dir, files, idx, FALSE, j->cancel,
                                                load_progress, j));
            g_ptr_array_free(files, TRUE);
            g_free(idx);
            g_free(dir);
        }
        g_ptr_array_add(j->c_ids, NULL);
        g_ptr_array_add(j->c_folders, NULL);
        g_ptr_array_add(j->c_names, NULL);
        j->result = summary_merge(parts, (char **) j->c_ids->pdata,
                                  (char **) j->c_folders->pdata, (char **) j->c_names->pdata);
        g_ptr_array_free(parts, TRUE);
        g_idle_add(load_done, j);
        return NULL;
    }

    if (j->acc) {   /* IMAP: lo que hay en la caché y sus marcas */
        GPtrArray *entries = mailsync_cached_entries(j->acc, j->folder);
        gsize      n = strlen(j->dir);
        guint      i;
        j->files = g_ptr_array_new_with_free_func((GDestroyNotify) sum_file_free);
        for (i = 0; i < entries->len; i++) {
            SyncEntry *e = entries->pdata[i];
            SumFile   *f = g_new0(SumFile, 1);
            f->rel = g_strdup(g_str_has_prefix(e->path, j->dir) ? e->path + n + 1 : e->path);
            f->uid = e->uid;
            f->unread = !e->seen;
            f->flagged = e->flagged;
            f->answered = e->answered;
            g_ptr_array_add(j->files, f);
        }
        g_ptr_array_unref(entries);
    }
    j->result = summary_load(j->dir, j->files, j->index, j->check_stat, j->cancel,
                             load_progress, j);
    g_idle_add(load_done, j);
    return NULL;
}

static void
stop_loading(MainWin *mw)
{
    mw->load_gen++;
    mw->loading = FALSE;
    mw->reload_pending = FALSE;
    if (mw->load_cancel)
        g_cancellable_cancel(mw->load_cancel);
    g_clear_object(&mw->load_cancel);
    if (mw->body_cancel)
        g_cancellable_cancel(mw->body_cancel);
    g_clear_object(&mw->body_cancel);
}

static void
start_load(MainWin *mw, LoadJob *j, gboolean keep_scroll)
{
    stop_loading(mw);
    mw->loading = TRUE;
    mw->load_cancel = g_cancellable_new();
    j->mw = mw;
    j->gen = mw->load_gen;
    j->keep_scroll = keep_scroll;
    j->cancel = g_object_ref(mw->load_cancel);
    g_thread_unref(g_thread_new("indice", load_thread, j));
}

/* Vacía la lista y olvida la carpeta mostrada */
static void
clear_list(MainWin *mw)
{
    stop_loading(mw);
    g_clear_pointer(&mw->body_hits, g_hash_table_destroy);
    g_signal_handlers_block_by_func(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                                    on_message_changed, mw);
    gtk_tree_view_set_model(GTK_TREE_VIEW(mw->list_view), NULL);
    msg_list_clear(mw->list);
    gtk_tree_view_set_model(GTK_TREE_VIEW(mw->list_view), GTK_TREE_MODEL(mw->list));
    g_signal_handlers_unblock_by_func(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                                      on_message_changed, mw);
    g_clear_pointer(&mw->sum, summary_unref);
    msgview_clear(mw->mv);
    g_clear_pointer(&mw->current_path, g_free);
}

static void
load_folder(MainWin *mw, const char *dir)
{
    LoadJob *j = g_new0(LoadJob, 1);

    clear_list(mw);
    g_clear_pointer(&mw->imap_acc, g_free);
    g_clear_pointer(&mw->imap_folder, g_free);
    j->dir = g_strdup(dir);
    j->index = summary_local_index(dir);
    j->check_stat = TRUE;
    set_status(mw, _("Reading messages…"));
    start_load(mw, j, FALSE);
}

void
mainwin_add_files(MainWin *mw, char **files)
{
    LoadJob *j = g_new0(LoadJob, 1);
    int      i;

    clear_list(mw);
    g_clear_pointer(&mw->imap_acc, g_free);
    g_clear_pointer(&mw->imap_folder, g_free);
    j->dir = g_strdup(G_DIR_SEPARATOR_S);
    j->files = g_ptr_array_new_with_free_func((GDestroyNotify) sum_file_free);
    for (i = 0; files && files[i]; i++) {
        SumFile *f = g_new0(SumFile, 1);
        f->rel = g_path_is_absolute(files[i]) ? g_strdup(files[i])
                                              : g_canonicalize_filename(files[i], NULL);
        g_ptr_array_add(j->files, f);
    }
    start_load(mw, j, FALSE);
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

/* keep_scroll: recarga de la misma carpeta (sincronización): no saltar */
/* Entrada combinada: las Entradas de todas las cuentas habilitadas */
static void
load_combined(MainWin *mw, gboolean keep_scroll)
{
    LoadJob   *j = g_new0(LoadJob, 1);
    GPtrArray *arr = accounts_get();
    guint      i;

    j->dir = g_strdup(G_DIR_SEPARATOR_S);
    j->c_ids = g_ptr_array_new_with_free_func(g_free);
    j->c_folders = g_ptr_array_new_with_free_func(g_free);
    j->c_names = g_ptr_array_new_with_free_func(g_free);
    for (i = 0; i < arr->len; i++) {
        Account *a = arr->pdata[i];
        if (!a->enabled || a->in_proto != PROTO_IMAP)
            continue;
        g_ptr_array_add(j->c_ids, g_strdup(a->id));
        g_ptr_array_add(j->c_folders, g_strdup("INBOX"));
        g_ptr_array_add(j->c_names, g_strdup(a->name));
    }
    start_load(mw, j, keep_scroll);
}

static void
load_imap_list(MainWin *mw, guint32 keep_uid, gboolean keep_scroll)
{
    LoadJob *j = g_new0(LoadJob, 1);

    j->acc = g_strdup(mw->imap_acc);
    j->folder = g_strdup(mw->imap_folder);
    j->dir = mailsync_cache_dir(mw->imap_acc, mw->imap_folder);
    j->index = g_build_filename(j->dir, ".resumen", NULL);
    mw->reselect_uid = keep_uid;
    start_load(mw, j, keep_scroll);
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
    clear_list(mw);
    load_imap_list(mw, 0, FALSE);   /* lo que haya en la caché, al instante */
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

    MsgRow *row = msg_list_row(mw->list, it);
    const char *acc = mw->imap_acc ? mw->imap_acc : row ? row->acc : NULL;
    const char *fol = mw->imap_acc ? mw->imap_folder : row ? row->folder : NULL;

    gtk_tree_model_get(GTK_TREE_MODEL(mw->list), it, L_PATH, &path, L_UID, &uid, -1);
    if (!path || g_file_test(path, G_FILE_TEST_EXISTS) || !acc || !uid)
        return path;
    {
        char       *dir = mailsync_cache_dir(acc, fol);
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
                if (!g_strcmp0(mw->current_path, path)) {
                    g_free(mw->current_path);
                    mw->current_path = g_strdup(found);
                }
                msg_list_set_path(mw->list, it, found);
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
        msg_list_row(mw->list, it)->unread = FALSE;
        msg_list_changed(mw->list, it);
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

/* ---------- Recibir: todas las cuentas, con barra de avance ---------- */

/* La barra no debe agrandar la barra de estado al aparecer: se le da el
 * alto del texto de estado (con el tema por defecto pedía 7 px más) */
static void
on_prog_size(GtkWidget *w, GtkRequisition *req, MainWin *mw)
{
    GtkWidget     *area = gtk_statusbar_get_message_area(GTK_STATUSBAR(mw->status));
    GtkRequisition r;

    gtk_widget_size_request(area, &r);
    if (r.height > 0 && req->height > r.height)
        req->height = r.height;
}

static gboolean
check_hide_cb(gpointer data)
{
    MainWin *mw = data;
    mw->check_hide = 0;
    if (!mw->check_left)
        gtk_widget_hide(mw->prog);
    return G_SOURCE_REMOVE;
}

static void
check_finish(MainWin *mw)
{
    guint ok = mw->check_total - mw->check_errors;

    if (mw->check_watchdog) {
        g_source_remove(mw->check_watchdog);
        mw->check_watchdog = 0;
    }
    g_clear_pointer(&mw->check_left, g_hash_table_destroy);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(mw->prog), 1.0);
    if (mw->check_errors) {
        char *t = g_strdup_printf(ngettext("%u account with errors", "%u accounts with errors",
                                           mw->check_errors), mw->check_errors);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(mw->prog), t);
        set_status(mw, ngettext("Mail checked: %u of %u account. See View → Connection Log.",
                                "Mail checked: %u of %u accounts. See View → Connection Log.",
                                mw->check_total), ok, mw->check_total);
        g_free(t);
    } else {
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(mw->prog), _("Done"));
        set_status(mw, ngettext("Mail checked in %u account", "Mail checked in %u accounts",
                                mw->check_total), mw->check_total);
    }
    netlog_set_who(NULL);
    netlog(mw->check_errors ? NETLOG_ERROR : NETLOG_INFO, "",
           _("Get Mail finished: %u of %u accounts without errors"), ok, mw->check_total);
    if (mw->check_hide)
        g_source_remove(mw->check_hide);
    mw->check_hide = g_timeout_add_seconds(mw->check_errors ? 8 : 2, check_hide_cb, mw);
}

/* Avance: cuentas terminadas más lo que lleva cada una de las que faltan */
static void
check_update(MainWin *mw, const char *acc_name, const char *step)
{
    GHashTableIter it;
    gpointer       k, v;
    double         f = mw->check_done;
    char          *t;

    g_hash_table_iter_init(&it, mw->check_left);
    while (g_hash_table_iter_next(&it, &k, &v))
        f += GPOINTER_TO_UINT(v) / 1000.0;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(mw->prog),
                                  mw->check_total ? MIN(f / mw->check_total, 1.0) : 0);
    t = acc_name ? g_strdup_printf("%u/%u · %s: %s", MIN(mw->check_done + 1, mw->check_total),
                                   mw->check_total, acc_name, step)
                 : g_strdup_printf("%u/%u", mw->check_done, mw->check_total);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(mw->prog), t);
    g_free(t);
}

static gboolean
check_watchdog_cb(gpointer data)
{
    MainWin *mw = data;
    /* una cuenta que no contestó en mucho rato (se detuvo, se borró…) */
    mw->check_watchdog = 0;
    if (mw->check_left) {
        mw->check_errors += g_hash_table_size(mw->check_left);
        mw->check_done = mw->check_total;
        check_finish(mw);
    }
    return G_SOURCE_REMOVE;
}

static void
check_kick_watchdog(MainWin *mw)
{
    if (mw->check_watchdog)
        g_source_remove(mw->check_watchdog);
    mw->check_watchdog = g_timeout_add_seconds(120, check_watchdog_cb, mw);
}

/* ---------- avance al sincronizar una carpeta ---------- */

static gboolean
sync_hide_cb(gpointer data)
{
    MainWin *mw = data;
    mw->sync_hide = 0;
    if (!mw->check_left)
        gtk_widget_hide(mw->prog);
    return G_SOURCE_REMOVE;
}

/* «Cuenta · Enviados: encabezados 234/1948 (12 %)» en la barra de abajo.
 * Mientras «Recibir» tiene la barra, ella manda. */
static void
sync_progress(MainWin *mw, const SyncEvent *ev, Account *a)
{
    const char *phase = !g_strcmp0(ev->text, "encabezados") ? _("headers")
                      : !g_strcmp0(ev->text, "mensajes")    ? _("messages")
                      : !g_strcmp0(ev->text, "lista")       ? _("message list")
                                                            : _("sizes and attachments");
    char       *folder, *t;
    double      f;

    if (mw->check_left || !ev->total)
        return;
    folder = folder_label_imap(ev->folder ? ev->folder : "INBOX");
    f = MIN((double) ev->uid / ev->total, 1.0);
    t = g_strdup_printf("%s · %s: %s %u/%u (%d %%)", a->name, folder, phase, ev->uid, ev->total,
                        (int) (f * 100));
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(mw->prog), f);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(mw->prog), t);
    gtk_widget_set_tooltip_text(mw->prog, t);
    gtk_widget_show(mw->prog);
    if (mw->check_hide) {
        g_source_remove(mw->check_hide);
        mw->check_hide = 0;
    }
    if (mw->sync_hide)
        g_source_remove(mw->sync_hide);
    /* terminada la etapa, se va en un momento; si se cortó, a los 15 s */
    mw->sync_hide = g_timeout_add_seconds(ev->uid >= ev->total ? 2 : 15, sync_hide_cb, mw);
    g_free(t);
    g_free(folder);
}

static void
on_get_mail(GtkWidget *w, MainWin *mw)
{
    GPtrArray *arr = accounts_get();
    guint      i;

    if (mw->check_left)   /* ya se está recibiendo */
        return;
    if (mw->offline) {
        set_status(mw, _("Working offline: click the cable icon to connect"));
        return;
    }
    mw->check_left = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    mw->check_total = mw->check_done = mw->check_errors = 0;
    for (i = 0; i < arr->len; i++) {
        Account *a = arr->pdata[i];
        if (!a->enabled || a->in_proto != PROTO_IMAP)
            continue;
        if (!ensure_started(mw, a, TRUE))
            continue;
        g_hash_table_insert(mw->check_left, g_strdup(a->id), GUINT_TO_POINTER(0));
        mw->check_total++;
        mailsync_sync_folders(a->id);
        mailsync_check(a->id, "INBOX");
        /* la carpeta abierta también, si no es la Entrada */
        if (mw->imap_acc && !strcmp(mw->imap_acc, a->id) &&
            g_ascii_strcasecmp(mw->imap_folder, "INBOX"))
            mailsync_sync_folder(a->id, mw->imap_folder);
    }
    if (!mw->imap_acc && !mw->combined && mw->current_key &&
        !g_str_has_prefix(mw->current_key, ACCOUNT_PREFIX))
        load_folder(mw, mw->current_key);   /* carpeta local: releerla */
    if (!mw->check_total) {
        g_clear_pointer(&mw->check_left, g_hash_table_destroy);
        set_status(mw, _("There are no enabled IMAP accounts to check"));
        return;
    }
    if (mw->check_hide) {
        g_source_remove(mw->check_hide);
        mw->check_hide = 0;
    }
    netlog_set_who(NULL);
    netlog(NETLOG_INFO, "", ngettext("Get Mail: %u account", "Get Mail: %u accounts",
                                     mw->check_total), mw->check_total);
    check_update(mw, NULL, NULL);
    gtk_widget_show(mw->prog);
    check_kick_watchdog(mw);
}

static void
on_connection_log(GtkWidget *w, MainWin *mw)
{
    logwin_show(GTK_WINDOW(mw->window));
}

/* ---------- el servidor no movió o no borró ---------- */

static gboolean
uid_in_set(const char *set, guint32 uid)
{
    char **parts = g_strsplit(set, ",", -1), **p;
    gboolean in = FALSE;

    for (p = parts; *p && !in; p++) {
        char   *colon = strchr(*p, ':');
        guint64 a = g_ascii_strtoull(*p, NULL, 10);
        guint64 b = colon ? g_ascii_strtoull(colon + 1, NULL, 10) : a;
        if (b < a) { guint64 t = a; a = b; b = t; }
        in = uid >= a && uid <= b;
    }
    g_strfreev(parts);
    return in;
}

static guint
uidset_count(const char *set)
{
    char **parts = g_strsplit(set, ",", -1), **p;
    guint  n = 0;

    for (p = parts; *p; p++) {
        char   *colon = strchr(*p, ':');
        guint64 a = g_ascii_strtoull(*p, NULL, 10);
        guint64 b = colon ? g_ascii_strtoull(colon + 1, NULL, 10) : a;
        n += (guint) (b >= a ? b - a + 1 : a - b + 1);
    }
    g_strfreev(parts);
    return n;
}

static void
move_failed(MainWin *mw, const SyncEvent *ev, Account *a)
{
    char      *pre = g_strdup_printf("%s\n%s\n", ev->account, ev->folder);
    guint      n = uidset_count(ev->uidset);
    char      *src = folder_label_imap(ev->folder), *dst = ev->path ? folder_label_imap(ev->path) : NULL;
    GString   *why = g_string_new(NULL);
    GtkWidget *dlg;

    /* que vuelvan a verse ya, sin esperar el vencimiento */
    if (mw->gone) {
        GHashTableIter it;
        gpointer       k;
        g_hash_table_iter_init(&it, mw->gone);
        while (g_hash_table_iter_next(&it, &k, NULL))
            if (g_str_has_prefix(k, pre) &&
                uid_in_set(ev->uidset, (guint32) g_ascii_strtoull((char *) k + strlen(pre), NULL, 10)))
                g_hash_table_iter_remove(&it);
    }
    g_free(pre);
    if (mw->sum && !mw->loading)
        refresh_view(mw, TRUE);

    g_string_append_printf(why, _("The server answered: %s"), ev->text);
    g_string_append(why, "\n\n");
    g_string_append_printf(why, ngettext("The message is still in «%s».",
                                         "The messages are still in «%s».", n), src);
    g_string_append(why, "\n\n");
    if (ev->uid >= 950)
        g_string_append_printf(why, _("The mailbox is almost full: it uses %.1f%% of its quota. "
                                      "With the quota full the server does not accept copies; "
                                      "empty the Trash or delete large messages and try again."),
                               ev->uid / 10.0);
    else if (ev->uid)
        g_string_append_printf(why, _("The mailbox uses %.1f%% of its quota. "
                                      "See View → Connection Log for details."), ev->uid / 10.0);
    else
        g_string_append(why, _("A common cause is a full mailbox (quota): the server then "
                               "refuses copies. See View → Connection Log for details."));

    netlog_set_who(a->name);
    netlog(NETLOG_ERROR, "IMAP", "%s", ev->text);
    set_status(mw, "%s: %s", a->name, ev->text);
    dlg = gtk_message_dialog_new(GTK_WINDOW(mw->window), GTK_DIALOG_DESTROY_WITH_PARENT,
                                 GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "%s", "");
    {
        char *title = dst ? g_strdup_printf(ngettext("Could not move %u message to «%s»",
                                                     "Could not move %u messages to «%s»", n),
                                            n, dst)
                          : g_strdup_printf(ngettext("Could not delete %u message",
                                                     "Could not delete %u messages", n), n);
        g_object_set(dlg, "text", title, NULL);
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", why->str);
        g_free(title);
    }
    gtk_window_set_title(GTK_WINDOW(dlg), a->name);
    g_signal_connect(dlg, "response", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_widget_show(dlg);
    g_string_free(why, TRUE);
    g_free(src);
    g_free(dst);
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
    case SYNC_EV_REPLY:
        if (ev->path) {
            open_message_window_in(mw, ev->path, ev->account, ev->folder, ev->uid);
            set_status(mw, "%s", "");
        } else {
            set_status(mw, _("Your reply was not found in %s"), ev->folder);
        }
        break;
    case SYNC_EV_FOLDER:
        if (mw->combined && !g_ascii_strcasecmp(ev->folder, "INBOX")) {
            if (mw->loading)
                mw->reload_pending = TRUE;
            else
                load_combined(mw, TRUE);
        } else if (current && !g_strcmp0(mw->imap_folder, ev->folder)) {
            if (mw->loading)   /* al terminar la carga en curso */
                mw->reload_pending = TRUE;
            else
                load_imap_list(mw, selected_uid(mw), TRUE);
        }
        break;
    case SYNC_EV_BODY:
        if ((current && !g_strcmp0(mw->imap_folder, ev->folder)) ||
            (mw->combined && !g_ascii_strcasecmp(ev->folder, "INBOX"))) {
            /* actualizar la fila y, si sigue seleccionada, mostrarla */
            GtkTreeIter it;
            gboolean    found = msg_list_find(mw->list, mw->combined ? ev->account : NULL,
                                              ev->uid, &it);
            if (found)
                msg_list_set_path(mw->list, &it, ev->path);
            if (mw->combined && !found)
                break;
            if (mw->pending_uid == ev->uid && mw->pending_compose) {
                compose_open(GTK_WINDOW(mw->window), mw->pending_compose, ev->path,
                             ev->account, ev->folder, ev->uid);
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
                   ev->type == SYNC_EV_CONNECTED ? _("connected") : ev->text);
        if (mw->check_left && g_hash_table_contains(mw->check_left, ev->account)) {
            if (ev->type == SYNC_EV_STATUS && ev->uid &&
                !g_ascii_strcasecmp(ev->folder ? ev->folder : "", "INBOX"))
                g_hash_table_insert(mw->check_left, g_strdup(ev->account),
                                    GUINT_TO_POINTER(MIN(ev->uid, 999)));
            check_update(mw, a->name,
                         ev->type == SYNC_EV_CONNECTED ? _("connected") : ev->text);
            check_kick_watchdog(mw);
        }
        break;
    case SYNC_EV_PROGRESS:
        sync_progress(mw, ev, a);
        break;
    case SYNC_EV_DONE:
        if (mw->check_left && g_hash_table_remove(mw->check_left, ev->account)) {
            mw->check_done++;
            if (!ev->uid)
                mw->check_errors++;
            if (!g_hash_table_size(mw->check_left))
                check_finish(mw);
            else {
                check_update(mw, NULL, NULL);
                check_kick_watchdog(mw);
            }
        }
        break;
    case SYNC_EV_ERROR:
        set_status(mw, "%s: %s", a->name, ev->text);
        break;
    case SYNC_EV_MOVE_FAILED:
        move_failed(mw, ev, a);
        break;
    case SYNC_EV_FOLDER_FAILED: {
        char      *name = folder_label_imap(ev->folder);
        const char *op = ev->path ? ev->path : "";
        char      *title = !strcmp(op, "crear")     ? g_strdup_printf(_("Could not create the folder «%s»"), name)
                         : !strcmp(op, "renombrar") ? g_strdup_printf(_("Could not rename the folder «%s»"), name)
                         : !strcmp(op, "vaciar")    ? g_strdup_printf(_("Could not empty «%s»"), name)
                         : !strcmp(op, "unir")      ? g_strdup_printf(_("Could not merge «%s»"), name)
                                                    : g_strdup_printf(_("Could not delete the folder «%s»"), name);
        GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(mw->window), GTK_DIALOG_DESTROY_WITH_PARENT,
                                                GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "%s", title);
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), _("The server answered: %s"),
                                                 ev->text);
        gtk_window_set_title(GTK_WINDOW(dlg), a->name);
        g_signal_connect(dlg, "response", G_CALLBACK(gtk_widget_destroy), NULL);
        gtk_widget_show(dlg);
        set_status(mw, "%s: %s", a->name, ev->text);
        mailsync_sync_folders(a->id);   /* por si la lista estaba vieja */
        g_free(title);
        g_free(name);
        break;
    }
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
            refresh_view(mw, FALSE);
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
    if (!mw->poll_id) {
        /* PELICANMAIL_POLL=segundos: revisar más seguido (para pruebas) */
        const char *poll = g_getenv("PELICANMAIL_POLL");
        mw->poll_id = g_timeout_add_seconds(poll && atoi(poll) > 0 ? atoi(poll) : POLL_SECONDS,
                                            on_poll, mw);
    }
}

/* ---------- señales ---------- */

static void
on_folder_changed(GtkTreeSelection *sel, MainWin *mw)
{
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
    /* otra carpeta: el filtro se limpia (no cuando solo se redibuja el
     * árbol, p. ej. al actualizar los contadores) */
    filter_reset(mw);
    mw->combined = FALSE;

    if (!strcmp(path, COMBINED_KEY)) {
        clear_list(mw);
        g_clear_pointer(&mw->imap_acc, g_free);
        g_clear_pointer(&mw->imap_folder, g_free);
        mw->combined = TRUE;
        set_status(mw, _("Reading messages…"));
        load_combined(mw, FALSE);
    } else if (g_str_has_prefix(path, ACCOUNT_PREFIX)) {
        Account *a = find_account(path + strlen(ACCOUNT_PREFIX));
        clear_list(mw);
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
    update_account_col(mw);
    g_free(path);
}

/* ---------- lectura: texto plano, fuente, HTML ---------- */

static void
on_plain_mono(GtkCheckMenuItem *mi, MainWin *mw)
{
    prefs_set_plain_mono(gtk_check_menu_item_get_active(mi));
}

static void
on_prefer_html(GtkCheckMenuItem *mi, MainWin *mw)
{
    prefs_set_prefer_html(gtk_check_menu_item_get_active(mi));
}

static void
on_body_font(GtkWidget *w, MainWin *mw)
{
    GtkWidget *d = gtk_font_selection_dialog_new(_("Plain Text Font"));
    gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(mw->window));
    gtk_font_selection_dialog_set_font_name(GTK_FONT_SELECTION_DIALOG(d), prefs_body_font());
    gtk_font_selection_dialog_set_preview_text(GTK_FONT_SELECTION_DIALOG(d),
        "> Re: Observación de Júpiter — seeing 3/5, f/15\n"
        "  0123456789 ¿Cómo andás? ñ á é í ó ú");
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        char *f = gtk_font_selection_dialog_get_font_name(GTK_FONT_SELECTION_DIALOG(d));
        prefs_set_body_font(f);
        if (!prefs_plain_mono())   /* elegir la fuente es querer verla */
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mw->mi_plain), TRUE);
        g_free(f);
    }
    gtk_widget_destroy(d);
}

/* «mailto:» en un mensaje: redactar a esa dirección */
static void
on_mailto(const char *addr, gpointer data)
{
    MainWin *mw = data;
    compose_open_to(GTK_WINDOW(mw->window), mw->imap_acc, addr);
}

/* ---------- Entrada combinada: mostrarla u ocultarla ---------- */

static void
update_account_col(MainWin *mw)
{
    gboolean compact = mw->layout == LAYOUT_COLUMNS && mw->show_preview;
    if (mw->col_account)
        gtk_tree_view_column_set_visible(mw->col_account, mw->combined && !compact);
}

static void
select_folder_key(MainWin *mw, const char *key)
{
    g_free(mw->current_key);
    mw->current_key = NULL;
    {
        char *k = g_strdup(key);
        mw->current_key = k;   /* reselect_current lo busca... */
        reselect_current(mw);
        mw->current_key = NULL;   /* ...y on_folder_changed lo abre */
        g_free(k);
    }
    on_folder_changed(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->folder_view)), mw);
}

static void
set_combined_enabled(MainWin *mw, gboolean on)
{
    if (mw->combined_ui)
        return;
    mw->combined_ui = TRUE;
    if (mw->mi_combined)
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mw->mi_combined), on);
    if (mw->tb_combined)
        gtk_toggle_tool_button_set_active(GTK_TOGGLE_TOOL_BUTTON(mw->tb_combined), on);
    mw->combined_ui = FALSE;
    if (on == conf_get_int("vista", "entrada_combinada", 0))
        return;
    conf_set_int("vista", "entrada_combinada", on);
    if (!on && mw->combined) {   /* se estaba mirando: dejar la lista vacía */
        clear_list(mw);
        mw->combined = FALSE;
        g_clear_pointer(&mw->current_key, g_free);
        update_account_col(mw);
    }
    mainwin_refresh_accounts(mw);
    if (on)
        select_folder_key(mw, COMBINED_KEY);
}

static void
on_combined_menu(GtkCheckMenuItem *mi, MainWin *mw)
{
    set_combined_enabled(mw, gtk_check_menu_item_get_active(mi));
}

static void
on_combined_tool(GtkToggleToolButton *b, MainWin *mw)
{
    set_combined_enabled(mw, gtk_toggle_tool_button_get_active(b));
}

/* ---------- árbol: densidad, ramas plegadas, menú de las cuentas ---------- */

/* 0 normal, 1 compacta, 2 muy compacta (Ver → Densidad del árbol) */
static void
apply_folder_density(MainWin *mw)
{
    static gboolean rc_done;
    int d = CLAMP(conf_get_int("arbol", "densidad", 2), 0, 2);
    /* normal: como antes; compacta: sin relleno; muy compacta: además
     * letra un poco más chica */
    int ypad = d == 0 ? 1 : 0;
    int i;

    if (!rc_done) {   /* triángulos chicos y sin separación extra entre filas */
        gtk_rc_parse_string("style \"pm-carpetas\" {\n"
                            "  GtkTreeView::expander-size = 10\n"
                            "  GtkTreeView::vertical-separator = 0\n"
                            "}\n"
                            "widget \"*pelicanmail-carpetas\" style \"pm-carpetas\"\n");
        rc_done = TRUE;
    }
    for (i = 0; i < 2; i++)
        if (mw->folder_cells[i])
            g_object_set(mw->folder_cells[i], "ypad", ypad, NULL);
    if (mw->folder_cells[1])
        g_object_set(mw->folder_cells[1], "scale", d == 2 ? 0.9 : 1.0,
                     "scale-set", d == 2, NULL);
    gtk_tree_view_columns_autosize(GTK_TREE_VIEW(mw->folder_view));
}

static void
on_density(GtkCheckMenuItem *mi, MainWin *mw)
{
    if (!gtk_check_menu_item_get_active(mi))
        return;
    conf_set_int("arbol", "densidad", GPOINTER_TO_INT(g_object_get_data(G_OBJECT(mi), "d")));
    apply_folder_density(mw);
}

/* Las ramas plegadas se recuerdan (por clave: cuenta o carpeta) */
static GHashTable *
folded_set(MainWin *mw)
{
    if (!mw->folded) {
        char  *v = conf_get_str("arbol", "plegadas");
        char **parts;
        int    i;
        mw->folded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        if (v) {
            parts = g_strsplit(v, "\t", -1);
            for (i = 0; parts[i]; i++)
                if (*parts[i])
                    g_hash_table_add(mw->folded, g_strdup(parts[i]));
            g_strfreev(parts);
            g_free(v);
        }
    }
    return mw->folded;
}

static void
save_folded(MainWin *mw)
{
    GHashTableIter hi;
    gpointer       k;
    GString       *g = g_string_new(NULL);
    g_hash_table_iter_init(&hi, folded_set(mw));
    while (g_hash_table_iter_next(&hi, &k, NULL))
        g_string_append_printf(g, "%s%s", g->len ? "\t" : "", (char *) k);
    conf_set_str("arbol", "plegadas", g->str);
    g_string_free(g, TRUE);
}

/* Abre los hijos de 'parent' que el usuario no había plegado (GTK los deja
 * cerrados al volver a abrir el padre) */
static void
expand_unfolded_children(MainWin *mw, GtkTreeIter *parent, GtkTreePath *pp)
{
    GtkTreeModel *m = GTK_TREE_MODEL(mw->folders);
    GtkTreeIter   c;
    gboolean      ok = gtk_tree_model_iter_children(m, &c, parent);
    while (ok) {
        if (gtk_tree_model_iter_has_child(m, &c)) {
            char        *k;
            GtkTreePath *p = gtk_tree_model_get_path(m, &c);
            gtk_tree_model_get(m, &c, F_PATH, &k, -1);
            if (!k || !g_hash_table_contains(folded_set(mw), k)) {
                gtk_tree_view_expand_row(GTK_TREE_VIEW(mw->folder_view), p, FALSE);
                expand_unfolded_children(mw, &c, p);
            }
            g_free(k);
            gtk_tree_path_free(p);
        }
        ok = gtk_tree_model_iter_next(m, &c);
    }
}

static void
on_folder_fold(GtkTreeView *tv, GtkTreeIter *it, GtkTreePath *p, MainWin *mw)
{
    char    *k;
    gboolean open = gtk_tree_view_row_expanded(tv, p);

    if (mw->folds_restoring)
        return;
    gtk_tree_model_get(GTK_TREE_MODEL(mw->folders), it, F_PATH, &k, -1);
    if (!k)
        return;
    if (open)
        g_hash_table_remove(folded_set(mw), k);
    else
        g_hash_table_add(folded_set(mw), g_strdup(k));
    g_free(k);
    save_folded(mw);
    if (open) {
        mw->folds_restoring = TRUE;
        expand_unfolded_children(mw, it, p);
        mw->folds_restoring = FALSE;
    }
}

/* Después de rearmar el árbol: todo abierto menos lo que el usuario plegó */
static void
restore_folds(MainWin *mw)
{
    mw->folds_restoring = TRUE;
    expand_unfolded_children(mw, NULL, NULL);
    mw->folds_restoring = FALSE;
}

static void on_accounts(GtkWidget *w, MainWin *mw);

static void
on_account_move(GtkWidget *item, MainWin *mw)
{
    Account *a = find_account(g_object_get_data(G_OBJECT(item), "cuenta"));
    if (a && accounts_move(a, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "d")))) {
        accounts_save(NULL);
        mainwin_refresh_accounts(mw);
    }
}

/* Clic derecho en una cuenta: subirla, bajarla o editar las cuentas */
/* ---------- carpetas IMAP: crear, renombrar, borrar, vaciar ---------- */

/* Datos de una carpeta de la caché (NULL si no está) */
static SyncFolder *
cached_folder(GPtrArray *fl, const char *raw)
{
    guint i;
    for (i = 0; i < fl->len; i++)
        if (!strcmp(((SyncFolder *) fl->pdata[i])->raw, raw))
            return fl->pdata[i];
    return NULL;
}

/* Separador de la cuenta y dónde van las carpetas de primer nivel: en
 * servidores donde todo cuelga de la Entrada («INBOX.algo») se crean ahí */
static char
account_delim(GPtrArray *fl, char **root)
{
    char  d = fl->len ? ((SyncFolder *) fl->pdata[0])->delim : '/';
    guint i, top = 0, under = 0;

    for (i = 0; i < fl->len; i++) {
        SyncFolder *f = fl->pdata[i];
        if (!g_ascii_strcasecmp(f->raw, "INBOX"))
            continue;
        if (!f->parent)
            top++;
        else if (!g_ascii_strncasecmp(f->raw, "INBOX", 5) && f->raw[5] == f->delim)
            under++;
    }
    *root = (!top && under) ? g_strdup_printf("INBOX%c", d) : g_strdup("");
    return d;
}

static gboolean
is_protected_folder(const char *raw, const SyncFolder *f)
{
    return !g_ascii_strcasecmp(raw, "INBOX") ||
           (f && f->special && (!strcmp(f->special, "\\Trash") || !strcmp(f->special, "\\Sent") ||
                                !strcmp(f->special, "\\Drafts")));
}

static gboolean
is_trash_like(const char *raw, const SyncFolder *f)
{
    char *base;
    gboolean r;
    if (f && f->special)
        return !strcmp(f->special, "\\Trash") || !strcmp(f->special, "\\Junk");
    base = f ? g_utf8_casefold(f->name, -1) : g_ascii_strdown(raw, -1);
    r = !strcmp(base, "trash") || !strcmp(base, "papelera") || !strcmp(base, "junk") ||
        !strcmp(base, "spam") || !strcmp(base, "deleted items") || !strcmp(base, "junk e-mail");
    g_free(base);
    return r;
}

/* Pide un nombre; NULL si se canceló. Avisa si lleva el separador. */
static char *
ask_folder_name(MainWin *mw, const char *title, const char *text, const char *initial, char delim)
{
    GtkWidget *dlg = gtk_dialog_new_with_buttons(title, GTK_WINDOW(mw->window),
                                                 GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                 GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                                 GTK_STOCK_OK, GTK_RESPONSE_OK, NULL);
    GtkWidget *box = gtk_vbox_new(FALSE, 6), *lbl = gtk_label_new(text), *entry = gtk_entry_new();
    char      *out = NULL;

    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    gtk_misc_set_alignment(GTK_MISC(lbl), 0, 0.5);
    gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_entry_set_text(GTK_ENTRY(entry), initial ? initial : "");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_widget_set_size_request(entry, 320, -1);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    gtk_widget_show_all(dlg);
    while (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
        char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))));
        if (!*t) {
            g_free(t);
            continue;
        }
        if (strchr(t, delim)) {
            GtkWidget *m = gtk_message_dialog_new(GTK_WINDOW(dlg), GTK_DIALOG_MODAL,
                                                  GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE,
                                                  _("The name cannot contain «%c»: the server "
                                                    "uses it to separate folders."), delim);
            gtk_dialog_run(GTK_DIALOG(m));
            gtk_widget_destroy(m);
            g_free(t);
            continue;
        }
        out = t;
        break;
    }
    gtk_widget_destroy(dlg);
    return out;
}

/* La carpeta que se ve es esta o está adentro: pasar a la Entrada */
static void
leave_if_current(MainWin *mw, const char *acc, const char *raw, char delim)
{
    char *pre = g_strdup_printf("%s%c", raw, delim);
    if (mw->imap_acc && !strcmp(mw->imap_acc, acc) && mw->imap_folder &&
        (!strcmp(mw->imap_folder, raw) || g_str_has_prefix(mw->imap_folder, pre))) {
        char *k = g_strconcat(IMAP_PREFIX, acc, "\nINBOX", NULL);
        select_folder_key(mw, k);
        g_free(k);
    }
    g_free(pre);
}

/* El menú guarda «cuenta» y «carpeta» (NULL = la cuenta) */
static gboolean
folder_op_ready(MainWin *mw, const char *acc, Account **out)
{
    Account *a = find_account(acc);
    if (!a || !ensure_started(mw, a, TRUE)) {
        set_status(mw, _("Offline: folders on the server cannot be changed"));
        return FALSE;
    }
    *out = a;
    return TRUE;
}

static void
on_folder_new(GtkWidget *mi, MainWin *mw)
{
    const char *acc = g_object_get_data(G_OBJECT(mi), "cuenta");
    const char *raw = g_object_get_data(G_OBJECT(mi), "carpeta");
    GPtrArray  *fl = mailsync_cached_folders(acc);
    char       *root = NULL, *name, *where, *text;
    char        d = account_delim(fl, &root);
    Account    *a;
    SyncFolder *pf = raw ? cached_folder(fl, raw) : NULL;

    if (pf && pf->delim)
        d = pf->delim;
    where = pf ? g_strdup(pf->name) : g_strdup(find_account(acc) ? find_account(acc)->name : acc);
    text = g_strdup_printf(_("Name of the new folder inside «%s»:"), where);
    name = ask_folder_name(mw, _("New Folder"), text, "", d);
    if (name && folder_op_ready(mw, acc, &a)) {
        char *enc = imap_utf8_to_mutf7(name);
        char *nraw = raw ? g_strdup_printf("%s%c%s", raw, d, enc) : g_strconcat(root, enc, NULL);
        if (cached_folder(fl, nraw)) {
            set_status(mw, _("There is already a folder called «%s» there"), name);
        } else {
            mailsync_create_folder(acc, nraw);
            set_status(mw, _("Creating the folder «%s»…"), name);
        }
        g_free(enc);
        g_free(nraw);
    }
    g_free(name); g_free(text); g_free(where); g_free(root);
    g_ptr_array_free(fl, TRUE);
}

static void
on_folder_rename(GtkWidget *mi, MainWin *mw)
{
    const char *acc = g_object_get_data(G_OBJECT(mi), "cuenta");
    const char *raw = g_object_get_data(G_OBJECT(mi), "carpeta");
    GPtrArray  *fl = mailsync_cached_folders(acc);
    SyncFolder *f = cached_folder(fl, raw);
    char        d = f && f->delim ? f->delim : '/';
    char       *name, *text;
    Account    *a;

    if (!f) {
        g_ptr_array_free(fl, TRUE);
        return;
    }
    text = g_strdup_printf(_("New name for «%s»:"), f->name);
    name = ask_folder_name(mw, _("Rename Folder"), text, f->name, d);
    if (name && strcmp(name, f->name) && folder_op_ready(mw, acc, &a)) {
        const char *cut = strrchr(raw, d);
        char *enc = imap_utf8_to_mutf7(name);
        char *nraw = cut ? g_strdup_printf("%.*s%c%s", (int) (cut - raw), raw, d, enc)
                         : g_strdup(enc);
        if (cached_folder(fl, nraw)) {
            set_status(mw, _("There is already a folder called «%s» there"), name);
        } else {
            leave_if_current(mw, acc, raw, d);
            mailsync_rename_folder(acc, raw, nraw);
            set_status(mw, _("Renaming «%s» to «%s»…"), f->name, name);
        }
        g_free(enc);
        g_free(nraw);
    }
    g_free(name);
    g_free(text);
    g_ptr_array_free(fl, TRUE);
}

static void
on_folder_delete(GtkWidget *mi, MainWin *mw)
{
    const char *acc = g_object_get_data(G_OBJECT(mi), "cuenta");
    const char *raw = g_object_get_data(G_OBJECT(mi), "carpeta");
    GPtrArray  *fl = mailsync_cached_folders(acc);
    SyncFolder *f = cached_folder(fl, raw);
    char       *pre, *primary;
    guint       i, kids = 0;
    Account    *a;

    if (!f) {
        g_ptr_array_free(fl, TRUE);
        return;
    }
    pre = g_strdup_printf("%s%c", raw, f->delim ? f->delim : '/');
    for (i = 0; i < fl->len; i++)
        if (g_str_has_prefix(((SyncFolder *) fl->pdata[i])->raw, pre))
            kids++;
    primary = g_strdup_printf(_("Delete the folder «%s»?"), f->name);
    if (confirm(mw, primary,
                kids ? _("The folder, its subfolders and all their messages are deleted from "
                         "the server. This cannot be undone.")
                     : _("The folder and all its messages are deleted from the server. "
                         "This cannot be undone."),
                GTK_STOCK_DELETE) &&
        folder_op_ready(mw, acc, &a)) {
        leave_if_current(mw, acc, raw, f->delim ? f->delim : '/');
        mailsync_delete_folder(acc, raw);
        set_status(mw, _("Deleting the folder «%s»…"), f->name);
    }
    g_free(primary);
    g_free(pre);
    g_ptr_array_free(fl, TRUE);
}

static void
on_folder_empty(GtkWidget *mi, MainWin *mw)
{
    const char *acc = g_object_get_data(G_OBJECT(mi), "cuenta");
    const char *raw = g_object_get_data(G_OBJECT(mi), "carpeta");
    GPtrArray  *fl = mailsync_cached_folders(acc);
    SyncFolder *f = cached_folder(fl, raw);
    char       *primary = g_strdup_printf(_("Empty «%s»?"), f ? f->name : raw);
    Account    *a;

    if (confirm(mw, primary, _("All the messages in this folder are deleted from the server "
                               "for good. This cannot be undone."), _("_Empty")) &&
        folder_op_ready(mw, acc, &a)) {
        mailsync_empty_folder(acc, raw);
        set_status(mw, _("Emptying «%s»…"), f ? f->name : raw);
    }
    g_free(primary);
    g_ptr_array_free(fl, TRUE);
}

/* Archivo → Nueva carpeta: dentro de la carpeta (o la cuenta) elegida */
static void
on_menu_new_folder(GtkWidget *w, MainWin *mw)
{
    GtkWidget *tmp = gtk_menu_item_new();
    char      *acc = NULL, *raw = NULL;

    g_object_ref_sink(tmp);
    if (mw->current_key && split_imap_key(mw->current_key, &acc, &raw)) {
        g_object_set_data_full(G_OBJECT(tmp), "cuenta", acc, g_free);
        g_object_set_data_full(G_OBJECT(tmp), "carpeta", raw, g_free);
    } else if (mw->current_key && g_str_has_prefix(mw->current_key, ACCOUNT_PREFIX)) {
        g_object_set_data_full(G_OBJECT(tmp), "cuenta",
                               g_strdup(mw->current_key + strlen(ACCOUNT_PREFIX)), g_free);
    } else {
        set_status(mw, _("Choose an account or a server folder in the folder list first"));
        g_object_unref(tmp);
        return;
    }
    on_folder_new(tmp, mw);
    g_object_unref(tmp);
}

/* Volver a pedir al servidor la lista de carpetas (las creadas desde otro
 * programa o el webmail aparecen) y los contadores */
static void
on_refresh_folders(GtkWidget *mi, MainWin *mw)
{
    const char *acc = g_object_get_data(G_OBJECT(mi), "cuenta");
    Account    *a;

    if (folder_op_ready(mw, acc, &a)) {
        mailsync_sync_folders(acc);
        set_status(mw, _("%s: refreshing the folder list…"), a->name);
    }
}

/* «Entrada/Sent» -> «Sent» */
static void
on_folder_to_top(GtkWidget *mi, MainWin *mw)
{
    const char *acc = g_object_get_data(G_OBJECT(mi), "cuenta");
    const char *raw = g_object_get_data(G_OBJECT(mi), "carpeta");
    GPtrArray  *fl = mailsync_cached_folders(acc);
    SyncFolder *f = cached_folder(fl, raw);
    Account    *a;

    if (f && folder_op_ready(mw, acc, &a)) {
        leave_if_current(mw, acc, raw, f->delim ? f->delim : '/');
        mailsync_rename_folder(acc, raw, raw + 6);
        set_status(mw, _("Moving «%s» out of the Inbox…"), f->name);
    }
    g_ptr_array_free(fl, TRUE);
}

/* «Entrada/Trash» dentro de la «Trash» de primer nivel */
static void
on_folder_merge(GtkWidget *mi, MainWin *mw)
{
    const char *acc = g_object_get_data(G_OBJECT(mi), "cuenta");
    const char *raw = g_object_get_data(G_OBJECT(mi), "carpeta");
    GPtrArray  *fl = mailsync_cached_folders(acc);
    SyncFolder *f = cached_folder(fl, raw);
    char       *primary, *secondary;
    Account    *a;

    if (!f) {
        g_ptr_array_free(fl, TRUE);
        return;
    }
    primary = g_strdup_printf(_("Merge «Inbox/%s» into «%s»?"), f->name, f->name);
    secondary = g_strdup_printf(_("All the messages of «Inbox/%s» are moved to the top-level "
                                  "«%s», and «Inbox/%s» is deleted. Another program set up to "
                                  "use «Inbox/%s» may need to be pointed to «%s»."),
                                f->name, f->name, f->name, f->name, f->name);
    if (confirm(mw, primary, secondary, _("_Merge")) && folder_op_ready(mw, acc, &a)) {
        leave_if_current(mw, acc, raw, f->delim ? f->delim : '/');
        mailsync_merge_folder(acc, raw, raw + 6);
        set_status(mw, _("Merging «Inbox/%s» into «%s»…"), f->name, f->name);
    }
    g_free(primary);
    g_free(secondary);
    g_ptr_array_free(fl, TRUE);
}

static GtkWidget *
folder_menu_item(GtkWidget *menu, const char *stock, const char *label, GCallback cb,
                 MainWin *mw, const char *acc, const char *raw, gboolean sensitive)
{
    GtkWidget *mi = gtk_image_menu_item_new_with_mnemonic(label);
    gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(mi),
                                  gtk_image_new_from_stock(stock, GTK_ICON_SIZE_MENU));
    g_object_set_data_full(G_OBJECT(mi), "cuenta", g_strdup(acc), g_free);
    g_object_set_data_full(G_OBJECT(mi), "carpeta", g_strdup(raw), g_free);
    gtk_widget_set_sensitive(mi, sensitive);
    g_signal_connect(mi, "activate", cb, mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    return mi;
}

/* Menú de una carpeta IMAP */
static gboolean
folder_popup(MainWin *mw, const char *key, GdkEventButton *ev)
{
    char       *acc = NULL, *raw = NULL;
    GPtrArray  *fl;
    SyncFolder *f;
    GtkWidget  *menu;
    gboolean    prot, online;

    if (!split_imap_key(key, &acc, &raw))
        return FALSE;
    fl = mailsync_cached_folders(acc);
    f = cached_folder(fl, raw);
    prot = is_protected_folder(raw, f);
    online = !mw->offline;
    menu = gtk_menu_new();
    folder_menu_item(menu, GTK_STOCK_NEW, _("_New Folder…"), G_CALLBACK(on_folder_new),
                     mw, acc, raw, online && !(f && f->noselect && FALSE));
    folder_menu_item(menu, GTK_STOCK_EDIT, _("_Rename…"), G_CALLBACK(on_folder_rename),
                     mw, acc, raw, online && !prot);
    folder_menu_item(menu, GTK_STOCK_DELETE, _("_Delete Folder…"), G_CALLBACK(on_folder_delete),
                     mw, acc, raw, online && !prot);
    /* «Entrada/Sent» y compañía: sacarla al primer nivel, o unirla con la
     * de primer nivel si ya hay una con ese nombre */
    if (f && f->parent && !g_ascii_strcasecmp(f->parent, "INBOX") && !prot) {
        const char *top = raw + 6;   /* después de «INBOX» y el separador */
        gboolean    kids = FALSE;
        char       *pre = g_strdup_printf("%s%c", raw, f->delim ? f->delim : '/');
        guint       q;
        for (q = 0; q < fl->len; q++)
            if (g_str_has_prefix(((SyncFolder *) fl->pdata[q])->raw, pre))
                kids = TRUE;
        g_free(pre);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        if (cached_folder(fl, top)) {
            char *l = g_strdup_printf(_("_Merge into «%s» (top level)…"), f->name);
            folder_menu_item(menu, GTK_STOCK_GOTO_TOP, l, G_CALLBACK(on_folder_merge),
                             mw, acc, raw, online && !kids);
            g_free(l);
        } else {
            folder_menu_item(menu, GTK_STOCK_GOTO_TOP, _("Move _Out of the Inbox"),
                             G_CALLBACK(on_folder_to_top), mw, acc, raw, online);
        }
    }
    if (is_trash_like(raw, f)) {
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        folder_menu_item(menu, GTK_STOCK_CLEAR, _("_Empty…"), G_CALLBACK(on_folder_empty),
                         mw, acc, raw, online);
    }
    gtk_widget_show_all(menu);
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, NULL, NULL, ev->button, ev->time);
    g_ptr_array_free(fl, TRUE);
    g_free(acc);
    g_free(raw);
    return TRUE;
}

static gboolean
on_folder_press(GtkWidget *tv, GdkEventButton *ev, MainWin *mw)
{
    GtkTreePath *p;
    GtkTreeIter  it;
    char        *key = NULL;
    GtkWidget   *menu, *mi;
    GPtrArray   *arr = accounts_get();
    Account     *a;
    int          d;

    if (ev->type != GDK_BUTTON_PRESS || ev->button != 3 ||
        !gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tv), ev->x, ev->y, &p, NULL, NULL, NULL))
        return FALSE;
    if (gtk_tree_model_get_iter(GTK_TREE_MODEL(mw->folders), &it, p))
        gtk_tree_model_get(GTK_TREE_MODEL(mw->folders), &it, F_PATH, &key, -1);
    gtk_tree_path_free(p);
    if (key && g_str_has_prefix(key, IMAP_PREFIX)) {
        gboolean r = folder_popup(mw, key, ev);
        g_free(key);
        return r;
    }
    if (!key || !g_str_has_prefix(key, ACCOUNT_PREFIX) ||
        !(a = find_account(key + strlen(ACCOUNT_PREFIX)))) {
        g_free(key);
        return FALSE;
    }
    menu = gtk_menu_new();
    if (a->in_proto == PROTO_IMAP) {
        folder_menu_item(menu, GTK_STOCK_REFRESH, _("_Refresh Folder List"),
                         G_CALLBACK(on_refresh_folders), mw, a->id, NULL,
                         !mw->offline && a->enabled);
        folder_menu_item(menu, GTK_STOCK_NEW, _("_New Folder…"), G_CALLBACK(on_folder_new),
                         mw, a->id, NULL, !mw->offline);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    }
    for (d = -1; d <= 1; d += 2) {
        mi = gtk_image_menu_item_new_with_mnemonic(d < 0 ? _("Move Account _Up")
                                                         : _("Move Account _Down"));
        gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(mi),
            gtk_image_new_from_stock(d < 0 ? GTK_STOCK_GO_UP : GTK_STOCK_GO_DOWN,
                                     GTK_ICON_SIZE_MENU));
        g_object_set_data_full(G_OBJECT(mi), "cuenta", g_strdup(a->id), g_free);
        g_object_set_data(G_OBJECT(mi), "d", GINT_TO_POINTER(d));
        gtk_widget_set_sensitive(mi, d < 0 ? arr->pdata[0] != a
                                           : arr->pdata[arr->len - 1] != a);
        g_signal_connect(mi, "activate", G_CALLBACK(on_account_move), mw);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    mi = gtk_image_menu_item_new_from_stock(GTK_STOCK_PREFERENCES, NULL);
    gtk_menu_item_set_label(GTK_MENU_ITEM(mi), _("Accounts…"));
    g_signal_connect(mi, "activate", G_CALLBACK(on_accounts), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    gtk_widget_show_all(menu);
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, NULL, NULL, ev->button, ev->time);
    g_free(key);
    return TRUE;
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

static void on_message_changed_in(GtkTreeSelection *sel, MainWin *mw);

static void
on_message_changed(GtkTreeSelection *sel, MainWin *mw)
{
    gboolean pushed = gtk_tree_selection_count_selected_rows(sel) == 1 && scope_selected(mw);
    on_message_changed_in(sel, mw);
    scope_pop(mw, pushed);
}

static void
on_message_changed_in(GtkTreeSelection *sel, MainWin *mw)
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
        mainwin_add_files(mw, (char **) arr->pdata);
        g_ptr_array_free(arr, TRUE);
        g_slist_free_full(names, g_free);
    }
    gtk_widget_destroy(dlg);
}

static void
on_reload(GtkWidget *w, MainWin *mw)
{
    /* volver a leer la carpeta mostrada (y pedirle novedades al servidor) */
    if (mw->combined) {
        GPtrArray *arr = accounts_get();
        guint      i;
        load_combined(mw, TRUE);
        for (i = 0; i < arr->len; i++)
            if (mailsync_running(((Account *) arr->pdata[i])->id))
                mailsync_sync_folder(((Account *) arr->pdata[i])->id, "INBOX");
    } else if (mw->imap_acc) {
        Account *a = find_account(mw->imap_acc);
        load_imap_list(mw, selected_uid(mw), TRUE);
        if (a && ensure_started(mw, a, TRUE))
            mailsync_sync_folder(mw->imap_acc, mw->imap_folder);
    } else if (mw->current_key && !g_str_has_prefix(mw->current_key, ACCOUNT_PREFIX)) {
        load_folder(mw, mw->current_key);
    }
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
    if (mw->check_watchdog)
        g_source_remove(mw->check_watchdog);
    if (mw->check_hide)
        g_source_remove(mw->check_hide);
    if (mw->sync_hide)
        g_source_remove(mw->sync_hide);
    g_clear_pointer(&mw->check_left, g_hash_table_destroy);
    g_clear_pointer(&mw->gone, g_hash_table_destroy);
    drag_stop_timers(mw);
    mw->poll_id = 0;
    mailsync_shutdown();
    addrbook_flush();
    gtk_main_quit();
}

/* ---------- exportar e importar todo ---------- */

static void
on_export_all(GtkWidget *w, MainWin *mw)
{
    addrbook_flush();   /* que la libreta del respaldo esté al día */
    save_split(mw);
    backup_export(GTK_WINDOW(mw->window));
}

static void
import_quit(gpointer data)
{
    on_quit(NULL, data);
}

static void
on_import(GtkWidget *w, MainWin *mw)
{
    backup_import(GTK_WINDOW(mw->window), import_quit, mw);
}

/* ---------- orden de la lista (se recuerda entre sesiones) ---------- */

static char *
config_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "pelicanmail", "pelicanmail.conf", NULL);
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

static char *
conf_get_str(const char *group, const char *key)
{
    GKeyFile *kf = g_key_file_new();
    char     *path = config_path(), *v = NULL;
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
        v = g_key_file_get_string(kf, group, key, NULL);
    g_key_file_free(kf);
    g_free(path);
    return v;
}

static void
conf_set_str(const char *group, const char *key, const char *v)
{
    GKeyFile *kf = g_key_file_new();
    char     *path = config_path(), *dir = g_path_get_dirname(path), *data;

    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_string(kf, group, key, v);
    data = g_key_file_to_data(kf, NULL, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(path, data, -1, NULL);
    g_free(data);
    g_free(dir);
    g_free(path);
    g_key_file_free(kf);
}

/* ---------- orden de las columnas (se arrastran por el encabezado) ---------- */

static void
save_col_order(GtkTreeView *tv, MainWin *mw)
{
    GList   *cols, *c;
    GString *g;

    if (mw->restoring_cols || !mw->col_compact)
        return;
    cols = gtk_tree_view_get_columns(tv);
    if (g_list_length(cols) != mw->n_list_cols) {   /* armando o destruyendo */
        g_list_free(cols);
        return;
    }
    g = g_string_new(NULL);
    for (c = cols; c; c = c->next)
        if (c->data != (gpointer) mw->col_compact)
            g_string_append_printf(g, "%s%d", g->len ? ";" : "",
                                   gtk_tree_view_column_get_sort_column_id(c->data));
    g_list_free(cols);
    conf_set_str("lista", "orden_columnas", g->str);
    g_string_free(g, TRUE);
}

static void
restore_col_order(MainWin *mw)
{
    char             *v = conf_get_str("lista", "orden_columnas");
    char            **ids;
    GtkTreeViewColumn *prev = NULL;
    int               i;

    if (!v)
        return;
    mw->restoring_cols = TRUE;
    ids = g_strsplit(v, ";", -1);
    for (i = 0; ids[i]; i++) {
        int    id = atoi(ids[i]);
        GList *cols = gtk_tree_view_get_columns(GTK_TREE_VIEW(mw->list_view)), *c;
        for (c = cols; c; c = c->next)
            if (c->data != (gpointer) mw->col_compact &&
                gtk_tree_view_column_get_sort_column_id(c->data) == id) {
                gtk_tree_view_move_column_after(GTK_TREE_VIEW(mw->list_view), c->data, prev);
                prev = c->data;
                break;
            }
        g_list_free(cols);
    }
    g_strfreev(ids);
    g_free(v);
    mw->restoring_cols = FALSE;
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
        /* alto fijo de fila (scroll fluido con miles de mensajes); se
         * vuelve a medir al pasar de una línea a dos */
        gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(mw->list_view), FALSE);
        for (i = 0; i < 4; i++)
            gtk_tree_view_column_set_visible(mw->col_wide[i], !compact);
        gtk_tree_view_column_set_visible(mw->col_compact, compact);
        msgview_set_attach_bottom(mw->mv, mw->layout == LAYOUT_COLUMNS);
        update_account_col(mw);
        gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(mw->list_view), TRUE);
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


static void open_message_window_in(MainWin *mw, const char *path, const char *acc,
                                   const char *folder, guint32 uid);

static void
open_message_window(MainWin *mw, const char *path, guint32 uid)
{
    open_message_window_in(mw, path, mw->imap_acc, mw->imap_folder, uid);
}

/* Un mensaje en su ventana; acc/folder/uid: dónde está (para responder,
 * borrar, marcar), que puede no ser la carpeta que se está mirando */
static void
open_message_window_in(MainWin *mw, const char *path, const char *acc, const char *folder,
                       guint32 uid)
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
    ctx->acc = g_strdup(acc);
    ctx->folder = g_strdup(folder);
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

    gboolean      pushed;

    if (!gtk_tree_model_get_iter(model, &it, p))
        return;
    pushed = scope_row(mw, &it);
    path = row_path(mw, &it);
    gtk_tree_model_get(model, &it, L_UID, &uid, -1);
    if (in_drafts_folder(mw)) {
        /* en Borradores, doble clic sigue escribiendo el borrador */
        start_compose_in(mw, COMPOSE_DRAFT);
    } else {
        open_message_window(mw, path, uid);
    }
    scope_pop(mw, pushed);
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
          "now? You can always do it later from the Accounts button.\n\n"
          "Coming from another computer? Import the backup made there with "
          "File → Export Everything."));
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Not now"), GTK_RESPONSE_CANCEL,
                           _("_Import a Backup…"), GTK_RESPONSE_APPLY,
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
    else if (r == GTK_RESPONSE_APPLY)
        on_import(NULL, mw);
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

/* ---------- mensajes que ya no están (movidos o borrados) ---------- */

/* Si el servidor no lo confirma en este tiempo (falló el traslado, sin
 * conexión…), el mensaje vuelve a mostrarse */
#define GONE_TTL 180   /* segundos */

/* Identidad de una fila: cuenta, carpeta y UID en IMAP; ruta del archivo
 * en las carpetas locales */
static char *
row_key(MainWin *mw, const MsgRow *r)
{
    const char *acc, *folder;

    if (!r)
        return NULL;
    if (!r->uid)
        return mw->sum ? summary_row_path(mw->sum, r) : NULL;
    acc = r->acc ? r->acc : mw->imap_acc;
    folder = r->folder ? r->folder : mw->imap_folder;
    if (!acc || !folder)
        return NULL;
    return g_strdup_printf("%s\n%s\n%u", acc, folder, r->uid);
}

/* Al rearmar la lista: TRUE si la fila es de un mensaje movido o borrado.
 * Las claves que el índice ya no tiene (el servidor lo confirmó) o que
 * vencieron se descartan. */
static GHashTable *
gone_begin(MainWin *mw)
{
    GHashTableIter it;
    gpointer       k, v;
    guint          now = (guint) (g_get_monotonic_time() / G_USEC_PER_SEC);
    GHashTable    *seen;

    if (!mw->gone)
        return NULL;
    g_hash_table_iter_init(&it, mw->gone);
    while (g_hash_table_iter_next(&it, &k, &v))
        if (GPOINTER_TO_UINT(v) <= now)
            g_hash_table_iter_remove(&it);
    if (!g_hash_table_size(mw->gone)) {
        g_clear_pointer(&mw->gone, g_hash_table_destroy);
        return NULL;
    }
    seen = g_hash_table_new(g_str_hash, g_str_equal);
    return seen;
}

static gboolean
gone_row(MainWin *mw, GHashTable *seen, const MsgRow *r)
{
    char    *k;
    gpointer orig;
    gboolean hit;

    if (!seen)
        return FALSE;
    k = row_key(mw, r);
    hit = k && g_hash_table_lookup_extended(mw->gone, k, &orig, NULL);
    if (hit)
        g_hash_table_add(seen, orig);
    g_free(k);
    return hit;
}

/* Las claves de la carpeta que se está mirando que no aparecieron ya no
 * están en el índice: el traslado se confirmó */
static void
gone_end(MainWin *mw, GHashTable *seen)
{
    GHashTableIter it;
    gpointer       k;

    if (!seen)
        return;
    g_hash_table_iter_init(&it, mw->gone);
    while (g_hash_table_iter_next(&it, &k, NULL)) {
        const char *key = k;
        gboolean    here;
        if (g_hash_table_contains(seen, key))
            continue;
        if (mw->combined) {
            here = strstr(key, "\nINBOX\n") != NULL;
        } else if (mw->imap_acc) {
            char *pre = g_strdup_printf("%s\n%s\n", mw->imap_acc, mw->imap_folder);
            here = g_str_has_prefix(key, pre);
            g_free(pre);
        } else {
            here = mw->sum && g_str_has_prefix(key, mw->sum->dir);
        }
        if (here)
            g_hash_table_iter_remove(&it);
    }
    g_hash_table_destroy(seen);
    if (!g_hash_table_size(mw->gone))
        g_clear_pointer(&mw->gone, g_hash_table_destroy);
}

/* Quita las filas de la lista y deja seleccionada la que sigue */
static void
remove_rows(MainWin *mw, GList *refs)
{
    guint        until = (guint) (g_get_monotonic_time() / G_USEC_PER_SEC) + GONE_TTL;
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
        {
            char *k = row_key(mw, msg_list_row(mw->list, &it));
            if (k) {
                if (!mw->gone)
                    mw->gone = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
                g_hash_table_insert(mw->gone, k, GUINT_TO_POINTER(until));
            }
        }
        msg_list_remove(mw->list, &it);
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

/* ---------- Entrada combinada: cada acción va a la cuenta de su fila ---------- */

/* Mientras dura, la ventana «mira» la Entrada de la cuenta de esa fila:
 * así las funciones de siempre (bajar, marcar, mover) sirven tal cual */
static gboolean
scope_push(MainWin *mw, const char *acc, const char *folder)
{
    if (!mw->combined || !acc)
        return FALSE;
    g_free(mw->imap_acc);
    g_free(mw->imap_folder);
    mw->imap_acc = g_strdup(acc);
    mw->imap_folder = g_strdup(folder);
    mw->combined = FALSE;
    return TRUE;
}

static void
scope_pop(MainWin *mw, gboolean pushed)
{
    if (!pushed)
        return;
    g_clear_pointer(&mw->imap_acc, g_free);
    g_clear_pointer(&mw->imap_folder, g_free);
    mw->combined = TRUE;
}

static gboolean
scope_row(MainWin *mw, GtkTreeIter *it)
{
    MsgRow *r = mw->combined ? msg_list_row(mw->list, it) : NULL;
    return r ? scope_push(mw, r->acc, r->folder) : FALSE;
}

static gboolean
scope_selected(MainWin *mw)
{
    GtkTreeIter it;
    return mw->combined && first_selected(mw, &it) && scope_row(mw, &it);
}

typedef void (*GroupFunc)(MainWin *mw, GList *refs, gpointer data);

/* Reparte las filas por cuenta y llama a 'f' con cada grupo */
static void
combined_each(MainWin *mw, GList *refs, GroupFunc f, gpointer data)
{
    GHashTable *groups = g_hash_table_new(g_str_hash, g_str_equal);   /* acc -> GList* */
    GHashTable *folders = g_hash_table_new(g_str_hash, g_str_equal);
    GList      *l, *keys, *k;

    for (l = refs; l; l = l->next) {
        GtkTreeIter it;
        MsgRow     *r;
        if (!ref_iter(mw, l->data, &it) || !(r = msg_list_row(mw->list, &it)) || !r->acc)
            continue;
        g_hash_table_insert(groups, (gpointer) r->acc,
                            g_list_append(g_hash_table_lookup(groups, r->acc), l->data));
        g_hash_table_insert(folders, (gpointer) r->acc, (gpointer) r->folder);
    }
    keys = g_hash_table_get_keys(groups);
    for (k = keys; k; k = k->next) {
        GList   *g = g_hash_table_lookup(groups, k->data);
        gboolean pushed = scope_push(mw, k->data, g_hash_table_lookup(folders, k->data));
        f(mw, g, data);
        scope_pop(mw, pushed);
        g_list_free(g);
    }
    g_list_free(keys);
    g_hash_table_destroy(groups);
    g_hash_table_destroy(folders);
}

static void set_flagged(MainWin *mw, GList *refs, gboolean on);
static void set_flagged_one(MainWin *mw, GList *refs, gboolean on);
static void
set_flagged_group(MainWin *mw, GList *refs, gpointer data)
{
    set_flagged(mw, refs, GPOINTER_TO_INT(data));
}

static void
set_flagged(MainWin *mw, GList *refs, gboolean on)
{
    if (mw->combined) {
        combined_each(mw, refs, set_flagged_group, GINT_TO_POINTER(on));
        return;
    }
    set_flagged_one(mw, refs, on);
}

static void
set_flagged_one(MainWin *mw, GList *refs, gboolean on)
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
        if (!mw->imap_acc) {
            char *np = local_set_flagged(path, on);
            if (!g_strcmp0(path, mw->current_path)) {
                g_free(mw->current_path);
                mw->current_path = g_strdup(np);
            }
            msg_list_set_path(mw->list, &it, np);
            g_free(np);
        }
        msg_list_row(mw->list, &it)->flagged = on;
        msg_list_changed(mw->list, &it);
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
set_unread_group(MainWin *mw, GList *refs, gpointer data)
{
    gboolean    unread = GPOINTER_TO_INT(data);
    GtkTreeIter it;
    GList      *l;
    char       *uidset;

    if (!mw->imap_acc || !refs)
        return;
    uidset = refs_uidset(mw, refs);
    mailsync_set_flag(mw->imap_acc, mw->imap_folder, uidset, 'S', !unread);
    for (l = refs; l; l = l->next)
        if (ref_iter(mw, l->data, &it)) {
            msg_list_row(mw->list, &it)->unread = unread;
            msg_list_changed(mw->list, &it);
        }
    g_free(uidset);
}

static void
on_toggle_unread(GtkWidget *w, MainWin *mw)
{
    GList      *refs = selected_refs(mw);
    GtkTreeIter it;
    gboolean    unread = FALSE;

    if (refs && ref_iter(mw, refs->data, &it))
        gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_UNREAD, &unread, -1);
    if (mw->combined)
        combined_each(mw, refs, set_unread_group, GINT_TO_POINTER(!unread));
    else
        set_unread_group(mw, refs, GINT_TO_POINTER(!unread));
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
folder_label_imap(const char *folder)
{
    return g_ascii_strcasecmp(folder, "INBOX") ? imap_mutf7_to_utf8(folder)
                                               : g_strdup(_("Inbox"));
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
typedef struct { const char *dest; gboolean move; } TransferArgs;
static void transfer_refs_one(MainWin *mw, GList *refs, const char *dest_key, gboolean move);
static void transfer_refs(MainWin *mw, GList *refs, const char *dest_key, gboolean move);

static void
transfer_group(MainWin *mw, GList *refs, gpointer data)
{
    TransferArgs *t = data;
    char         *self = g_strconcat(IMAP_PREFIX, mw->imap_acc, "\n", mw->imap_folder, NULL);
    if (strcmp(self, t->dest))   /* a su misma carpeta no */
        transfer_refs(mw, refs, t->dest, t->move);
    g_free(self);
}

static void
transfer_refs(MainWin *mw, GList *refs, const char *dest_key, gboolean move)
{
    if (mw->combined) {
        TransferArgs t = { dest_key, move };
        combined_each(mw, refs, transfer_group, &t);
        return;
    }
    transfer_refs_one(mw, refs, dest_key, move);
}

static void
transfer_refs_one(MainWin *mw, GList *refs, const char *dest_key, gboolean move)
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

static void delete_refs_one(MainWin *mw, GList *refs);
static void
delete_group(MainWin *mw, GList *refs, gpointer data)
{
    delete_refs_one(mw, refs);
}

static void
delete_refs(MainWin *mw, GList *refs)
{
    if (mw->combined)
        combined_each(mw, refs, delete_group, NULL);
    else
        delete_refs_one(mw, refs);
}

static void
delete_refs_one(MainWin *mw, GList *refs)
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

static void start_compose_in(MainWin *mw, ComposeMode mode);

static void
start_compose(MainWin *mw, ComposeMode mode)
{
    gboolean pushed = mode != COMPOSE_NEW && scope_selected(mw);
    start_compose_in(mw, mode);
    scope_pop(mw, pushed);
}

static void
start_compose_in(MainWin *mw, ComposeMode mode)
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
    if (mw->imap_acc || mw->combined)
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

/* ---------- «respondido»: abrir la respuesta ---------- */

/* Valor de un encabezado (sin plegar), leyendo solo el principio del archivo */
static char *
read_header(const char *path, const char *name)
{
    FILE    *f = fopen(path, "r");
    char     line[4096];
    GString *val = NULL;
    gsize    nl = strlen(name);

    if (!f)
        return NULL;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '\n' || (line[0] == '\r' && line[1] == '\n'))
            break;   /* fin de los encabezados */
        if (val && (line[0] == ' ' || line[0] == '\t')) {   /* continuación */
            g_string_append(val, g_strchomp(line));
            continue;
        }
        if (val)
            break;
        if (!g_ascii_strncasecmp(line, name, nl) && line[nl] == ':')
            val = g_string_new(g_strstrip(line + nl + 1));
    }
    fclose(f);
    return val ? g_string_free(val, FALSE) : NULL;
}

/* «<abc@host>» -> «abc@host» (como lo busca el servidor) */
static char *
bare_id(const char *v)
{
    const char *a = v ? strchr(v, '<') : NULL, *b = a ? strchr(a, '>') : NULL;
    if (a && b && b > a + 1)
        return g_strndup(a + 1, b - a - 1);
    return v && *v ? g_strdup(v) : NULL;
}

/* Carpetas locales: busca en las carpetas de enviados (por nombre) */
static char *
find_local_reply(MainWin *mw, const char *id)
{
    static const char *names[] = { "sent", "enviados", "sent items", "sent messages", NULL };
    static const char *subs[] = { "cur", "new", "", NULL };
    GDir       *d;
    const char *e;
    char       *found = NULL;

    if (!mw->root || !(d = g_dir_open(mw->root, 0, NULL)))
        return NULL;
    while (!found && (e = g_dir_read_name(d))) {
        const char *shown = e[0] == '.' ? e + 1 : e;
        char       *dir;
        int         k;
        gboolean    is_sent = FALSE;
        for (k = 0; names[k]; k++)
            is_sent |= !g_ascii_strcasecmp(shown, names[k]);
        if (!is_sent)
            continue;
        dir = g_build_filename(mw->root, e, NULL);
        for (k = 0; subs[k] && !found; k++) {
            char       *sd = *subs[k] ? g_build_filename(dir, subs[k], NULL) : g_strdup(dir);
            GDir       *sdd = g_dir_open(sd, 0, NULL);
            const char *f;
            while (!found && sdd && (f = g_dir_read_name(sdd))) {
                char *p = g_build_filename(sd, f, NULL);
                if (g_file_test(p, G_FILE_TEST_IS_REGULAR)) {
                    char *irt = read_header(p, "In-Reply-To");
                    char *refs = (irt && strstr(irt, id)) ? NULL : read_header(p, "References");
                    if ((irt && strstr(irt, id)) || (refs && strstr(refs, id)))
                        found = g_strdup(p);
                    g_free(irt);
                    g_free(refs);
                }
                g_free(p);
            }
            if (sdd)
                g_dir_close(sdd);
            g_free(sd);
        }
        g_free(dir);
    }
    g_dir_close(d);
    return found;
}

static void
find_reply(MainWin *mw, const char *path)
{
    char *mid = read_header(path, "Message-ID");
    char *id = bare_id(mid);

    g_free(mid);
    if (!id) {
        set_status(mw, _("This message has no Message-ID: its reply cannot be found"));
        return;
    }
    if (mw->imap_acc) {
        Account *a = find_account(mw->imap_acc);
        char    *sent = mailsync_special_folder(mw->imap_acc, "\\Sent");
        if (!sent)
            set_status(mw, _("This account has no Sent folder"));
        else if (a && ensure_started(mw, a, TRUE)) {
            mailsync_find_reply(mw->imap_acc, sent, id);
            set_status(mw, _("Looking for your reply in %s…"), sent);
        }
        g_free(sent);
    } else {
        char *found = find_local_reply(mw, id);
        if (found)
            open_message_window_in(mw, found, NULL, NULL, 0);
        else
            set_status(mw, _("Your reply was not found in the Sent folder"));
        g_free(found);
    }
    g_free(id);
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
    } else if (ev->button == 1 && col == mw->col_replied &&
               !(ev->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK))) {
        /* clic en la flecha: abrir la respuesta */
        GtkTreeIter it;
        gboolean    ans = FALSE;
        char       *path = NULL;
        if (gtk_tree_model_get_iter(GTK_TREE_MODEL(mw->list), &it, p))
            gtk_tree_model_get(GTK_TREE_MODEL(mw->list), &it, L_ANSWERED, &ans,
                               L_PATH, &path, -1);
        if (ans && path) {
            gboolean pushed = scope_row(mw, &it);
            find_reply(mw, path);
            scope_pop(mw, pushed);
            handled = TRUE;
        }
        g_free(path);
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
    if (key && (g_str_has_prefix(key, ACCOUNT_PREFIX) || !strcmp(key, COMBINED_KEY) ||
                !g_strcmp0(key, mw->current_key)))
        g_clear_pointer(&key, g_free);
    return key;
}

/* ---------- arrastrar sobre el árbol: bordes y carpetas cerradas ---------- */

#define EDGE 28   /* píxeles del borde donde empieza a desplazarse */

static gboolean
drag_scroll_cb(gpointer data)
{
    MainWin       *mw = data;
    GtkAdjustment *adj = gtk_tree_view_get_vadjustment(GTK_TREE_VIEW(mw->folder_view));
    double         v = gtk_adjustment_get_value(adj) + mw->drag_scroll_speed;
    double         max = gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj);

    gtk_adjustment_set_value(adj, CLAMP(v, 0, MAX(max, 0)));
    return G_SOURCE_CONTINUE;
}

static void
drag_stop_timers(MainWin *mw)
{
    if (mw->drag_scroll_id) {
        g_source_remove(mw->drag_scroll_id);
        mw->drag_scroll_id = 0;
    }
    if (mw->drag_expand_id) {
        g_source_remove(mw->drag_expand_id);
        mw->drag_expand_id = 0;
    }
    if (mw->drag_expand_path) {
        gtk_tree_path_free(mw->drag_expand_path);
        mw->drag_expand_path = NULL;
    }
}

/* Cerca del borde de arriba o de abajo: desplazar, más rápido cuanto más
 * cerca */
static void
drag_edge_scroll(MainWin *mw, int x, int y)
{
    GtkTreeView *tv = GTK_TREE_VIEW(mw->folder_view);
    GdkRectangle vis;
    int          tx, ty, top, bottom, speed = 0;

    gtk_tree_view_get_visible_rect(tv, &vis);
    gtk_tree_view_convert_widget_to_tree_coords(tv, x, y, &tx, &ty);
    top = ty - vis.y;
    bottom = vis.y + vis.height - ty;
    if (top < EDGE)
        speed = -(2 + (EDGE - MAX(top, 0)) / 2);
    else if (bottom < EDGE)
        speed = 2 + (EDGE - MAX(bottom, 0)) / 2;
    mw->drag_scroll_speed = speed;
    if (speed && !mw->drag_scroll_id)
        mw->drag_scroll_id = g_timeout_add(30, drag_scroll_cb, mw);
    else if (!speed && mw->drag_scroll_id) {
        g_source_remove(mw->drag_scroll_id);
        mw->drag_scroll_id = 0;
    }
}

static gboolean
drag_expand_cb(gpointer data)
{
    MainWin *mw = data;
    mw->drag_expand_id = 0;
    if (mw->drag_expand_path)
        gtk_tree_view_expand_row(GTK_TREE_VIEW(mw->folder_view), mw->drag_expand_path, FALSE);
    return G_SOURCE_REMOVE;
}

/* Quedarse un momento sobre una carpeta cerrada la abre */
static void
drag_hover_expand(MainWin *mw, GtkTreePath *p)
{
    if (p && mw->drag_expand_path && !gtk_tree_path_compare(p, mw->drag_expand_path))
        return;   /* la misma: sigue esperando */
    if (mw->drag_expand_id) {
        g_source_remove(mw->drag_expand_id);
        mw->drag_expand_id = 0;
    }
    if (mw->drag_expand_path) {
        gtk_tree_path_free(mw->drag_expand_path);
        mw->drag_expand_path = NULL;
    }
    if (p && !gtk_tree_view_row_expanded(GTK_TREE_VIEW(mw->folder_view), p)) {
        mw->drag_expand_path = gtk_tree_path_copy(p);
        mw->drag_expand_id = g_timeout_add(700, drag_expand_cb, mw);
    }
}

static gboolean
on_folder_drag_motion(GtkWidget *w, GdkDragContext *ctx, int x, int y, guint time,
                      MainWin *mw)
{
    char        *key = folder_key_at(mw, x, y);
    GtkTreePath *p = NULL;

    drag_edge_scroll(mw, x, y);
    {
        GtkTreePath *hp = NULL;
        gtk_tree_view_get_dest_row_at_pos(GTK_TREE_VIEW(w), x, y, &hp, NULL);
        drag_hover_expand(mw, hp);
        if (hp)
            gtk_tree_path_free(hp);
    }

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
    /* también llega justo antes de soltar */
    drag_stop_timers(mw);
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

static void     filter_paint(MainWin *mw);

static void
apply_filter(MainWin *mw)
{
    const char *t = gtk_entry_get_text(GTK_ENTRY(mw->filter_entry));
    char       *trim = g_strstrip(g_strdup(t));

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
    filter_paint(mw);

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
        refresh_view(mw, FALSE);
        if (mw->filter_waiting)
            set_status(mw, _("Searching the message contents on the server…"));
        else if (mw->filter_text && (mw->filter_fields & FILTER_BODY))
            set_status(mw, _("Offline: the contents cannot be searched, only subject, "
                             "sender and recipients"));
    } else {
        /* el contenido se vuelve a buscar con el texto nuevo */
        if (mw->body_cancel)
            g_cancellable_cancel(mw->body_cancel);
        g_clear_object(&mw->body_cancel);
        g_clear_pointer(&mw->body_hits, g_hash_table_destroy);
        refresh_view(mw, FALSE);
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

/* Mientras hay un filtro el cuadro se pinta de verde pastel: lo que se ve
 * no es toda la carpeta. Rojo pastel solo cuando ya terminó de buscar y no
 * hay ninguna coincidencia (mientras busca el servidor o el contenido local
 * sigue verde, todavía puede aparecer algo). */
static void
filter_paint(MainWin *mw)
{
    static const GdkColor verde = { 0, 0xD8D8, 0xF2F2, 0xD8D8 };
    static const GdkColor rojo  = { 0, 0xFAFA, 0xD4D4, 0xD4D4 };
    const GdkColor *c = NULL;

    if (!mw->filter_entry)
        return;
    if (mw->filter_text) {
        gboolean pending = mw->filter_waiting || mw->body_cancel || mw->loading;
        c = (!pending && mw->list && msg_list_length(mw->list) == 0) ? &rojo : &verde;
    }
    gtk_widget_modify_base(mw->filter_entry, GTK_STATE_NORMAL, c);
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
    filter_paint(mw);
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
    add_menu_item(m, GTK_STOCK_NEW, _("New Fol_der…"), accel, 0, 0,
                  G_CALLBACK(on_menu_new_folder), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_SAVE_AS, _("_Export Everything…"), accel, 0, 0,
                  G_CALLBACK(on_export_all), mw);
    add_menu_item(m, GTK_STOCK_OPEN, _("_Import…"), accel, 0, 0,
                  G_CALLBACK(on_import), mw);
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
    {   /* lectura y redacción: texto plano, fuente, HTML */
        GtkWidget *it;
        gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
        it = gtk_check_menu_item_new_with_mnemonic(_("_Plain Text in Monospace Font"));
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(it), prefs_plain_mono());
        gtk_widget_set_tooltip_text(it, _("Read and write messages as plain text, with the "
                                          "font chosen below"));
        g_signal_connect(it, "toggled", G_CALLBACK(on_plain_mono), mw);
        gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
        mw->mi_plain = it;
        it = gtk_image_menu_item_new_from_stock(GTK_STOCK_SELECT_FONT, NULL);
        gtk_menu_item_set_label(GTK_MENU_ITEM(it), _("Plain Text _Font…"));
        gtk_menu_item_set_use_underline(GTK_MENU_ITEM(it), TRUE);
        g_signal_connect(it, "activate", G_CALLBACK(on_body_font), mw);
        gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
        it = gtk_check_menu_item_new_with_mnemonic(_("Show _HTML When the Message Has It"));
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(it), prefs_prefer_html());
        gtk_widget_set_tooltip_text(it, _("Otherwise the plain text is shown, and the HTML "
                                          "button over the message switches"));
        g_signal_connect(it, "toggled", G_CALLBACK(on_prefer_html), mw);
        gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
        gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    }
    mw->mi_combined = gtk_check_menu_item_new_with_mnemonic(_("All _Inboxes Together"));
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mw->mi_combined),
                                   conf_get_int("vista", "entrada_combinada", 0));
    gtk_widget_set_tooltip_text(mw->mi_combined,
        _("Show the Inboxes of all accounts in one list, with the account of each message"));
    g_signal_connect(mw->mi_combined, "toggled", G_CALLBACK(on_combined_menu), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), mw->mi_combined);
    {   /* alto de las filas del árbol de carpetas */
        GtkWidget  *sub = gtk_menu_new(), *item;
        GSList     *grp = NULL;
        const char *names[3] = { _("_Normal"), _("_Compact"), _("_Very Compact") };
        int         i, cur = CLAMP(conf_get_int("arbol", "densidad", 2), 0, 2);
        for (i = 0; i < 3; i++) {
            item = gtk_radio_menu_item_new_with_mnemonic(grp, names[i]);
            grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(item));
            g_object_set_data(G_OBJECT(item), "d", GINT_TO_POINTER(i));
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), i == cur);
            g_signal_connect(item, "toggled", G_CALLBACK(on_density), mw);
            gtk_menu_shell_append(GTK_MENU_SHELL(sub), item);
        }
        item = gtk_menu_item_new_with_mnemonic(_("Folder Tree _Density"));
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), sub);
        gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
        gtk_menu_shell_append(GTK_MENU_SHELL(m), item);
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_REFRESH, _("_Reload Folder"), accel, GDK_KEY_F5,
                  0, G_CALLBACK(on_reload), mw);
    add_menu_item(m, GTK_STOCK_REFRESH, _("_Get Mail from All Accounts"), accel, GDK_KEY_l,
                  GDK_CONTROL_MASK | GDK_SHIFT_MASK, G_CALLBACK(on_get_mail), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_DIALOG_INFO, _("Connection _Log"), accel, 0, 0,
                  G_CALLBACK(on_connection_log), mw);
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
                _("Check for new mail in all accounts (Ctrl+Shift+L)"),
                G_CALLBACK(on_get_mail), mw);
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
    {   /* Entrada combinada */
        GtkToolItem *t = gtk_toggle_tool_button_new();
        gtk_tool_button_set_label(GTK_TOOL_BUTTON(t), _("All Inboxes"));
        gtk_tool_button_set_icon_widget(GTK_TOOL_BUTTON(t),
            gtk_image_new_from_pixbuf(gdk_pixbuf_scale_simple(icon_get(ICON_INBOX), 24, 24,
                                                              GDK_INTERP_NEAREST)));
        gtk_tool_item_set_is_important(t, TRUE);
        gtk_widget_set_tooltip_text(GTK_WIDGET(t),
            _("Inboxes of all accounts together, with the account of each message"));
        gtk_toggle_tool_button_set_active(GTK_TOGGLE_TOOL_BUTTON(t),
                                          conf_get_int("vista", "entrada_combinada", 0));
        g_signal_connect(t, "toggled", G_CALLBACK(on_combined_tool), mw);
        gtk_toolbar_insert(GTK_TOOLBAR(tb), t, -1);
        mw->tb_combined = t;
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

    mw->folders = gtk_tree_store_new(F_N, G_TYPE_STRING, G_TYPE_STRING, GDK_TYPE_PIXBUF);
    mw->folder_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(mw->folders));
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(col, _("Folders"));
    r = gtk_cell_renderer_pixbuf_new();
    gtk_tree_view_column_pack_start(col, r, FALSE);
    gtk_tree_view_column_add_attribute(col, r, "pixbuf", F_ICON);
    mw->folder_cells[0] = r;
    r = gtk_cell_renderer_text_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_add_attribute(col, r, "markup", F_NAME);
    mw->folder_cells[1] = r;
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->folder_view), col);
    /* triángulos para plegar, como Sylpheed; chicos para que el árbol no
     * se vaya muy a la derecha (cada nivel se corre lo que mide uno) */
    gtk_widget_set_name(mw->folder_view, "pelicanmail-carpetas");
    gtk_tree_view_set_show_expanders(GTK_TREE_VIEW(mw->folder_view), TRUE);
    gtk_tree_view_set_level_indentation(GTK_TREE_VIEW(mw->folder_view), 0);
    apply_folder_density(mw);
    g_signal_connect(mw->folder_view, "row-collapsed", G_CALLBACK(on_folder_fold), mw);
    g_signal_connect(mw->folder_view, "row-expanded", G_CALLBACK(on_folder_fold), mw);
    g_signal_connect(mw->folder_view, "button-press-event", G_CALLBACK(on_folder_press), mw);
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
    /* todas de ancho fijo: GTK no tiene que medir cada fila */
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, width > 0 ? width : 250);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
    return col;
}

/* Todas las filas del mismo alto, con o sin emojis. Una fuente de reemplazo
 * (la de los emojis, o las cajitas con el código si no hay ninguna) puede
 * ser más alta que la del texto, y GTK midiría distinto esas filas al
 * moverse con el teclado: la lista «saltaba» un par de píxeles. */
static void
fix_row_heights(GtkWidget *tv, GtkStyle *prev, MainWin *mw)
{
    PangoLayout *l = gtk_widget_create_pango_layout(tv, NULL);
    int          h1, h2;
    GList       *cols, *c;

    pango_layout_set_markup(l, "<b>Ág</b> Ág \xf0\x9f\x98\x80\xf0\x9f\x93\x9a", -1);
    pango_layout_get_pixel_size(l, NULL, &h1);
    pango_layout_set_markup(l, "<b>Ág</b>  <small>Ág</small>\n<b>Ág</b> \xf0\x9f\x98\x80", -1);
    pango_layout_get_pixel_size(l, NULL, &h2);
    g_object_unref(l);

    cols = gtk_tree_view_get_columns(GTK_TREE_VIEW(tv));
    for (c = cols; c; c = c->next) {
        GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(c->data)), *k;
        int    h = c->data == (gpointer) mw->col_compact ? h2 : h1;
        for (k = cells; k; k = k->next) {
            gint ypad;
            gtk_cell_renderer_get_padding(k->data, NULL, &ypad);
            gtk_cell_renderer_set_fixed_size(k->data, -1, h + 2 * ypad);
        }
        g_list_free(cells);
    }
    g_list_free(cols);
    if (gtk_tree_view_get_fixed_height_mode(GTK_TREE_VIEW(tv))) {   /* volver a medir */
        gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(tv), FALSE);
        gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(tv), TRUE);
    }
}

static void
compact_cell(GtkTreeViewColumn *c, GtkCellRenderer *r, GtkTreeModel *m,
             GtkTreeIter *it, gpointer data)
{
    char    *from, *subj, *date, *markup;
    gboolean unread;

    char    *acc;

    gtk_tree_model_get(m, it, L_FROM, &from, L_SUBJECT, &subj, L_DATESTR, &date,
                       L_UNREAD, &unread, L_ACCOUNT, &acc, -1);
    markup = g_markup_printf_escaped(unread ? "<b>%s</b>  <small>%s%s%s</small>\n<b>%s</b>"
                                            : "<b>%s</b>  <small>%s%s%s</small>\n%s",
                                     from ? from : "", date ? date : "",
                                     acc ? " · " : "", acc ? acc : "", subj ? subj : "");
    g_free(acc);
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
    else if (col == L_ANSWERED && v)
        pb = icon_get(ICON_REPLIED);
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

    mw->list = msg_list_new();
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

    /* flecha: respondido. Clic para abrir la respuesta */
    r = gtk_cell_renderer_pixbuf_new();
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_set_cell_data_func(col, r, icon_cell, GINT_TO_POINTER(L_ANSWERED), NULL);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, 30);
    gtk_tree_view_column_set_sort_column_id(col, L_ANSWERED);
    gtk_tree_view_column_set_widget(col, header_pixbuf(ICON_REPLIED,
        _("Replied: click the arrow of a message to open your reply")));
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->list_view), col);
    mw->col_replied = col;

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
    mw->col_crypto_hdr = col;

    mw->col_wide[1] = add_text_col(mw->list_view, _("Subject"), L_SUBJECT, L_SUBJECT, TRUE, -1);
    mw->col_wide[0] = add_text_col(mw->list_view, _("From"), L_FROM, L_FROM, FALSE, 200);
    mw->col_wide[2] = add_text_col(mw->list_view, _("Date"), L_DATESTR, L_DATE, FALSE, 130);
    col = add_text_col(mw->list_view, _("Size"), L_SIZESTR, L_SIZE, FALSE, 75);
    mw->col_wide[3] = col;
    /* de qué cuenta es cada mensaje: solo en la Entrada combinada */
    mw->col_account = add_text_col(mw->list_view, _("Account"), L_ACCOUNT, L_ACCOUNT,
                                   FALSE, 110);
    gtk_tree_view_column_set_visible(mw->col_account, FALSE);
    gtk_tree_view_move_column_after(GTK_TREE_VIEW(mw->list_view), mw->col_account,
                                    mw->col_crypto_hdr);

    /* columna compacta: «remitente · fecha» arriba, asunto abajo */
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(col, _("Messages"));
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_set_cell_data_func(col, r, compact_cell, NULL, NULL);
    gtk_tree_view_column_set_expand(col, TRUE);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, 200);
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

    fix_row_heights(mw->list_view, NULL, mw);
    g_signal_connect(mw->list_view, "style-set", G_CALLBACK(fix_row_heights), mw);
    {   /* las columnas se reordenan arrastrando el encabezado */
        GList *cols = gtk_tree_view_get_columns(GTK_TREE_VIEW(mw->list_view)), *c;
        for (c = cols; c; c = c->next)
            gtk_tree_view_column_set_reorderable(c->data, c->data != (gpointer) mw->col_compact);
        g_list_free(cols);
    }
    {
        GList *cols = gtk_tree_view_get_columns(GTK_TREE_VIEW(mw->list_view));
        mw->n_list_cols = g_list_length(cols);
        g_list_free(cols);
    }
    restore_col_order(mw);
    g_signal_connect(mw->list_view, "columns-changed", G_CALLBACK(save_col_order), mw);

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

    body_set_mailto_func(on_mailto, mw);   /* «mailto:» en un mensaje */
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
    /* avance de «Recibir»: oculta mientras no se recibe */
    mw->prog = gtk_progress_bar_new();
    gtk_widget_set_size_request(mw->prog, 340, -1);
    gtk_progress_bar_set_ellipsize(GTK_PROGRESS_BAR(mw->prog), PANGO_ELLIPSIZE_END);
    gtk_widget_set_no_show_all(mw->prog, TRUE);
    gtk_widget_set_name(mw->prog, "pelicanmail-progreso");
    gtk_rc_parse_string("style \"pm-progreso\" {\n"
                        "  ythickness = 1\n"
                        "  GtkProgressBar::yspacing = 0\n"
                        "  GtkProgressBar::min-horizontal-bar-height = 1\n"
                        "}\n"
                        "widget \"*.pelicanmail-progreso\" style \"pm-progreso\"\n");
    g_signal_connect_after(mw->prog, "size-request", G_CALLBACK(on_prog_size), mw);
    gtk_box_pack_end(GTK_BOX(mw->status), mw->prog, FALSE, FALSE, 2);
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

/* Traer la ventana al frente (otra vez se abrió PelicanMail) */
void
mainwin_present(MainWin *mw)
{
    GdkWindow *w = gtk_widget_get_window(mw->window);
    gtk_window_deiconify(GTK_WINDOW(mw->window));
    if (w)   /* con la hora del servidor X el gestor de ventanas no lo frena */
        gtk_window_present_with_time(GTK_WINDOW(mw->window), gdk_x11_get_server_time(w));
    else
        gtk_window_present(GTK_WINDOW(mw->window));
}
