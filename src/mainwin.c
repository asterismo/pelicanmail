/* mainwin.c - ventana principal: carpetas | lista / vista previa
 * PelicanMail - GPLv3 o posterior */
#include <string.h>
#include <gdk/gdkkeysyms.h>
#include "mainwin.h"
#include "msgview.h"
#include "message.h"
#include "account.h"
#include "accountdlg.h"

#define PELICANMAIL_VERSION "0.1.0"
#define LOAD_BATCH 40
#define ACCOUNT_PREFIX "cuenta:"   /* F_PATH de las filas de cuentas */

enum { F_NAME, F_PATH, F_ICON, F_N };
enum { L_ATTACH, L_CRYPTO, L_FROM, L_SUBJECT, L_DATESTR, L_DATE, L_PATH,
       L_SIZESTR, L_SIZE, L_NATT, L_CRYPTOK, L_N };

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
    gboolean      syncing_menu;
};

enum { LAYOUT_CLASSIC = 0, LAYOUT_COLUMNS = 1 };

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

        gtk_tree_store_append(mw->folders, &it, parent);
        gtk_tree_store_set(mw->folders, &it, F_NAME, shown, F_PATH, full,
                           F_ICON, GTK_STOCK_DIRECTORY, -1);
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
        char       *label = a->is_default ? g_strdup_printf("%s ★", a->name)
                                          : g_strdup(a->name);
        gtk_tree_store_append(mw->folders, &it, NULL);
        gtk_tree_store_set(mw->folders, &it, F_NAME, label, F_PATH, key,
                           F_ICON, GTK_STOCK_NETWORK, -1);
        g_free(label);
        g_free(key);
    }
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
    gtk_tree_store_append(mw->folders, &it, NULL);
    gtk_tree_store_set(mw->folders, &it, F_NAME, base, F_PATH, dir,
                       F_ICON, GTK_STOCK_HARDDISK, -1);
    g_free(base);
    add_subfolders(mw, &it, dir, 0);

    gtk_tree_view_expand_all(GTK_TREE_VIEW(mw->folder_view));
    p = gtk_tree_model_get_path(GTK_TREE_MODEL(mw->folders), &it);
    gtk_tree_view_set_cursor(GTK_TREE_VIEW(mw->folder_view), p, NULL, FALSE);
    gtk_tree_path_free(p);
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

    gtk_list_store_append(mw->list, &it);
    gtk_list_store_set(mw->list, &it,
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

static gboolean
load_batch(gpointer data)
{
    MainWin *mw = data;
    guint    n = 0;

    while (mw->pending_pos < mw->pending->len && n < LOAD_BATCH) {
        const char *path = g_ptr_array_index(mw->pending, mw->pending_pos++);
        MsgSummary *s = msg_summary_new(path);
        if (s) {
            list_append_summary(mw, s);
            msg_summary_free(s);
        }
        n++;
    }
    if (mw->pending_pos < mw->pending->len) {
        set_status(mw, "Leyendo mensajes… %u de %u",
                   mw->pending_pos, mw->pending->len);
        return TRUE;
    }
    set_status(mw, "%d mensajes",
               gtk_tree_model_iter_n_children(GTK_TREE_MODEL(mw->list), NULL));
    mw->load_id = 0;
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
    if (files->len == 0) {
        set_status(mw, "Carpeta vacía");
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
    if (g_str_has_prefix(path, ACCOUNT_PREFIX)) {
        GPtrArray *arr = accounts_get();
        guint      i;
        stop_loading(mw);
        gtk_list_store_clear(mw->list);
        msgview_clear(mw->mv);
        g_free(mw->current_path);
        mw->current_path = NULL;
        for (i = 0; i < arr->len; i++) {
            Account *a = arr->pdata[i];
            if (g_strcmp0(a->id, path + strlen(ACCOUNT_PREFIX)) == 0)
                set_status(mw, "%s — %s en %s. La conexión al servidor llega en la "
                           "etapa 3; por ahora podés editar la cuenta en Editar → Cuentas.",
                           a->email, account_proto_name(a->in_proto), a->in_server);
        }
    } else {
        load_folder(mw, path);
    }
    g_free(path);
}

static void
accounts_changed_cb(gpointer data)
{
    mainwin_refresh_accounts(data);
}

static void
on_accounts(GtkWidget *w, MainWin *mw)
{
    accounts_dialog_run(GTK_WINDOW(mw->window), accounts_changed_cb, mw);
}

static void
on_new_account(GtkWidget *w, MainWin *mw)
{
    if (account_wizard_run(GTK_WINDOW(mw->window)))
        mainwin_refresh_accounts(mw);
}

static void
on_message_changed(GtkTreeSelection *sel, MainWin *mw)
{
    GtkTreeModel *model;
    GtkTreeIter   it;
    char         *path;
    GError       *err = NULL;

    if (!gtk_tree_selection_get_selected(sel, &model, &it))
        return;
    gtk_tree_model_get(model, &it, L_PATH, &path, -1);
    if (!mw->show_preview) {      /* sin vista previa no se carga nada */
        g_free(path);
        return;
    }
    if (g_strcmp0(path, mw->current_path) != 0) {
        if (!msgview_show_file(mw->mv, path, &err)) {
            set_status(mw, "Error: %s", err->message);
            g_clear_error(&err);
        }
        g_free(mw->current_path);
        mw->current_path = path;
    } else {
        g_free(path);
    }
}

static void
on_open_folder(GtkWidget *w, MainWin *mw)
{
    GtkWidget *dlg = gtk_file_chooser_dialog_new("Abrir carpeta de correo",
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
    GtkWidget     *dlg = gtk_file_chooser_dialog_new("Abrir mensaje",
        GTK_WINDOW(mw->window), GTK_FILE_CHOOSER_ACTION_OPEN,
        GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
        GTK_STOCK_OPEN, GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter *f = gtk_file_filter_new();

    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_filter_set_name(f, "Mensajes de correo (*.eml)");
    gtk_file_filter_add_pattern(f, "*.eml");
    gtk_file_filter_add_mime_type(f, "message/rfc822");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), f);
    f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Todos los archivos");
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
    const char *authors[] = { "Sculptor Astro Soft", NULL };
    gtk_show_about_dialog(GTK_WINDOW(mw->window),
        "program-name", "PelicanMail",
        "version", PELICANMAIL_VERSION,
        "comments", "Cliente de correo liviano en GTK2",
        "license", "GNU GPL versión 3 o posterior",
        "authors", authors,
        "logo-icon-name", "pelicanmail",
        NULL);
}

static void save_split(MainWin *mw);

static void
on_quit(GtkWidget *w, MainWin *mw)
{
    save_split(mw);
    stop_loading(mw);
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

/* ---------- mensaje en ventana propia (doble clic) ---------- */

static void
on_msgwin_destroy(GtkWidget *w, MsgView *mv)
{
    msgview_free(mv);
}

static void
open_message_window(MainWin *mw, const char *path)
{
    MsgView   *mv = msgview_new();
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GError    *err = NULL;
    char      *title;

    gtk_window_set_default_size(GTK_WINDOW(win), 820, 620);
    gtk_container_add(GTK_CONTAINER(win), msgview_widget(mv));
    msgview_set_thumbnails(mv, mw->show_thumbs);
    g_signal_connect(win, "destroy", G_CALLBACK(on_msgwin_destroy), mv);
    if (!msgview_show_file(mv, path, &err)) {
        set_status(mw, "Error: %s", err->message);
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

    if (!gtk_tree_model_get_iter(model, &it, p))
        return;
    gtk_tree_model_get(model, &it, L_PATH, &path, -1);
    open_message_window(mw, path);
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
                               "¡Bienvenido a PelicanMail!");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        "Todavía no configuraste ninguna cuenta de correo. ¿Querés hacerlo "
        "ahora? Siempre podés hacerlo después desde el botón Cuentas.");
    gtk_dialog_add_buttons(GTK_DIALOG(d), "Ahora _no", GTK_RESPONSE_CANCEL,
                           "_Configurar una cuenta", GTK_RESPONSE_ACCEPT, NULL);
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

static GtkWidget *
header_icon(const char *icon, const char *tip)
{
    GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU);
    gtk_widget_set_tooltip_text(img, tip);
    gtk_widget_show(img);
    return img;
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
    add_menu_item(m, GTK_STOCK_DIRECTORY, "Abrir _carpeta…", accel, GDK_KEY_o,
                  GDK_CONTROL_MASK | GDK_SHIFT_MASK, G_CALLBACK(on_open_folder), mw);
    add_menu_item(m, GTK_STOCK_OPEN, "Abrir _mensaje…", accel, GDK_KEY_o,
                  GDK_CONTROL_MASK, G_CALLBACK(on_open_message), mw);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_QUIT, "_Salir", accel, GDK_KEY_q,
                  GDK_CONTROL_MASK, G_CALLBACK(on_quit), mw);
    top = gtk_menu_item_new_with_mnemonic("_Archivo");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);

    m = gtk_menu_new();
    add_menu_item(m, GTK_STOCK_PREFERENCES, "_Cuentas…", accel, 0, 0,
                  G_CALLBACK(on_accounts), mw);
    add_menu_item(m, GTK_STOCK_ADD, "_Nueva cuenta…", accel, 0, 0,
                  G_CALLBACK(on_new_account), mw);
    top = gtk_menu_item_new_with_mnemonic("_Editar");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);

    m = gtk_menu_new();
    mw->mi_preview = gtk_check_menu_item_new_with_mnemonic("_Vista previa del mensaje");
    gtk_widget_add_accelerator(mw->mi_preview, "activate", accel, GDK_KEY_F8, 0,
                               GTK_ACCEL_VISIBLE);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), mw->mi_preview);
    mw->mi_thumbs = gtk_check_menu_item_new_with_mnemonic("_Miniaturas de imágenes adjuntas");
    gtk_menu_shell_append(GTK_MENU_SHELL(m), mw->mi_thumbs);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    {
        GSList *grp = NULL;
        const char *names[2] = { "Diseño _clásico (lista arriba, mensaje abajo)",
                                 "Diseño en _3 columnas" };
        int i;
        for (i = 0; i < 2; i++) {
            mw->mi_layout[i] = gtk_radio_menu_item_new_with_mnemonic(grp, names[i]);
            grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(mw->mi_layout[i]));
            g_object_set_data(G_OBJECT(mw->mi_layout[i]), "layout", GINT_TO_POINTER(i));
            gtk_menu_shell_append(GTK_MENU_SHELL(m), mw->mi_layout[i]);
        }
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add_menu_item(m, GTK_STOCK_REFRESH, "_Recargar carpeta", accel, GDK_KEY_F5,
                  0, G_CALLBACK(on_reload), mw);
    top = gtk_menu_item_new_with_mnemonic("_Ver");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);

    m = gtk_menu_new();
    add_menu_item(m, GTK_STOCK_ABOUT, "_Acerca de", accel, 0, 0,
                  G_CALLBACK(on_about), mw);
    top = gtk_menu_item_new_with_mnemonic("Ay_uda");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), m);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);
    return bar;
}

static GtkWidget *
build_toolbar(MainWin *mw)
{
    GtkWidget  *tb = gtk_toolbar_new();
    GtkToolItem *it;

    gtk_toolbar_set_style(GTK_TOOLBAR(tb), GTK_TOOLBAR_BOTH);
    it = gtk_tool_button_new_from_stock(GTK_STOCK_DIRECTORY);
    gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), "Carpeta");
    gtk_widget_set_tooltip_text(GTK_WIDGET(it), "Abrir una carpeta de correo (Maildir o .eml)");
    g_signal_connect(it, "clicked", G_CALLBACK(on_open_folder), mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), it, -1);

    it = gtk_tool_button_new_from_stock(GTK_STOCK_OPEN);
    gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), "Mensaje");
    gtk_widget_set_tooltip_text(GTK_WIDGET(it), "Abrir archivos .eml");
    g_signal_connect(it, "clicked", G_CALLBACK(on_open_message), mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), it, -1);

    it = gtk_tool_button_new_from_stock(GTK_STOCK_REFRESH);
    gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), "Recargar");
    g_signal_connect(it, "clicked", G_CALLBACK(on_reload), mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), it, -1);

    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    it = gtk_tool_button_new_from_stock(GTK_STOCK_PREFERENCES);
    gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), "Cuentas");
    gtk_widget_set_tooltip_text(GTK_WIDGET(it), "Agregar, editar o eliminar cuentas de correo");
    g_signal_connect(it, "clicked", G_CALLBACK(on_accounts), mw);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), it, -1);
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
    gtk_tree_view_column_set_title(col, "Carpetas");
    r = gtk_cell_renderer_pixbuf_new();
    gtk_tree_view_column_pack_start(col, r, FALSE);
    gtk_tree_view_column_add_attribute(col, r, "stock-id", F_ICON);
    r = gtk_cell_renderer_text_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_add_attribute(col, r, "text", F_NAME);
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->folder_view), col);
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
    col = gtk_tree_view_column_new_with_attributes(title, r, "text", col_text, NULL);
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
    char *from, *subj, *date, *markup;

    gtk_tree_model_get(m, it, L_FROM, &from, L_SUBJECT, &subj, L_DATESTR, &date, -1);
    markup = g_markup_printf_escaped("<b>%s</b>  <small>%s</small>\n%s",
                                     from ? from : "", date ? date : "", subj ? subj : "");
    g_object_set(r, "markup", markup, NULL);
    g_free(markup); g_free(from); g_free(subj); g_free(date);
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
                                  G_TYPE_INT, G_TYPE_INT);
    gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(mw->list), L_FROM,
                                    sort_collate, GINT_TO_POINTER(L_FROM), NULL);
    gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(mw->list), L_SUBJECT,
                                    sort_collate, GINT_TO_POINTER(L_SUBJECT), NULL);
    load_sort(mw);
    g_signal_connect(mw->list, "sort-column-changed", G_CALLBACK(on_sort_changed), mw);
    mw->list_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(mw->list));
    gtk_tree_view_set_rules_hint(GTK_TREE_VIEW(mw->list_view), TRUE);
    gtk_tree_view_set_search_column(GTK_TREE_VIEW(mw->list_view), L_SUBJECT);

    r = gtk_cell_renderer_pixbuf_new();
    col = gtk_tree_view_column_new_with_attributes("", r, "icon-name", L_ATTACH, NULL);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, 34);
    gtk_tree_view_column_set_sort_column_id(col, L_NATT);
    gtk_tree_view_column_set_widget(col, header_icon("mail-attachment", "Ordenar por adjuntos"));
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->list_view), col);

    r = gtk_cell_renderer_pixbuf_new();
    col = gtk_tree_view_column_new_with_attributes("", r, "stock-id", L_CRYPTO, NULL);
    g_object_set(r, "stock-size", GTK_ICON_SIZE_MENU, NULL);
    gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
    gtk_tree_view_column_set_fixed_width(col, 34);
    gtk_tree_view_column_set_sort_column_id(col, L_CRYPTOK);
    gtk_tree_view_column_set_widget(col, header_icon("dialog-password", "Ordenar por firma/cifrado"));
    gtk_tree_view_append_column(GTK_TREE_VIEW(mw->list_view), col);

    mw->col_wide[0] = add_text_col(mw->list_view, "De", L_FROM, L_FROM, FALSE, 200);
    mw->col_wide[1] = add_text_col(mw->list_view, "Asunto", L_SUBJECT, L_SUBJECT, TRUE, -1);
    mw->col_wide[2] = add_text_col(mw->list_view, "Fecha", L_DATESTR, L_DATE, FALSE, 130);
    col = add_text_col(mw->list_view, "Tamaño", L_SIZESTR, L_SIZE, FALSE, 75);
    mw->col_wide[3] = col;

    /* columna compacta: «remitente · fecha» arriba, asunto abajo */
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    col = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(col, "Mensajes");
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

    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(mw->list_view)),
                     "changed", G_CALLBACK(on_message_changed), mw);
    g_signal_connect(mw->list_view, "row-activated", G_CALLBACK(on_message_activated), mw);
    gtk_widget_set_tooltip_text(mw->list_view, NULL);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), mw->list_view);
    return sw;
}

MainWin *
mainwin_new(void)
{
    MainWin       *mw = g_new0(MainWin, 1);
    GtkAccelGroup *accel = gtk_accel_group_new();
    GtkWidget     *vbox, *hpaned, *frame;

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

    mw->list_box = build_message_list(mw);
    mw->mv = msgview_new();
    frame = gtk_frame_new(NULL);
    gtk_frame_set_shadow_type(GTK_FRAME(frame), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(frame), msgview_widget(mw->mv));
    mw->preview = frame;

    mw->status = gtk_statusbar_new();
    gtk_box_pack_start(GTK_BOX(vbox), mw->status, FALSE, FALSE, 0);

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
    set_status(mw, "Listo. Abrí una carpeta de correo (Maildir o .eml) con Archivo → Abrir carpeta.");
    return mw;
}
