/* addrbook.c - libreta de direcciones: conocidas, contactos y grupos
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <gdk/gdkkeysyms.h>
#include "addrbook.h"
#include "tbstyle.h"
#include "account.h"
#include "icons.h"
#include "i18n.h"

typedef struct {
    char *name;      /* puede ser NULL */
    char *email;
} Addr;

typedef struct {
    char      *name;
    GPtrArray *members;   /* char* direcciones */
} Group;

enum { K_GROUP, K_CONTACT, K_KNOWN };
/* modelo de autocompletar */
enum { C_ICON, C_MARKUP, C_INSERT, C_SEARCH, C_KIND, C_N };

static GHashTable   *known;      /* dirección en minúsculas -> Addr* */
static GHashTable   *contacts;   /* ídem */
static GPtrArray    *groups;     /* Group* */
static GtkListStore *comp_store;
static guint         save_known_id;
static gboolean      known_dirty;

typedef struct { guint id; AbChangedFunc f; gpointer data; } Listener;
static GList        *listeners;
static guint         next_listener = 1;
static AbWriteFunc   write_func;
static gpointer      write_data;

/* ====================================================================
 * Utilidades
 * ==================================================================== */

static void
addr_free(Addr *a)
{
    g_free(a->name);
    g_free(a->email);
    g_free(a);
}

static void
group_free(Group *g)
{
    g_free(g->name);
    g_ptr_array_free(g->members, TRUE);
    g_free(g);
}

static char *
key_of(const char *email)
{
    return g_ascii_strdown(email, -1);
}

static char *
data_path(const char *name)
{
    return g_build_filename(g_get_user_data_dir(), "pelicanmail", name, NULL);
}

static gboolean
is_own(const char *email)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; i < arr->len; i++)
        if (!g_ascii_strcasecmp(((Account *) arr->pdata[i])->email, email))
            return TRUE;
    return FALSE;
}

/* «Nombre <dirección>», o solo la dirección */
static char *
format_addr(const char *name, const char *email)
{
    InternetAddress *ia;
    char            *s;
    if (!name || !*name)
        return g_strdup(email);
    ia = internet_address_mailbox_new(name, email);
    s = internet_address_to_string(ia, NULL, FALSE);
    g_object_unref(ia);
    return s;
}

static void
notify_changed(void)
{
    GList *l;
    for (l = listeners; l; l = l->next) {
        Listener *li = l->data;
        li->f(li->data);
    }
}

guint
addrbook_connect_changed(AbChangedFunc f, gpointer data)
{
    Listener *li = g_new0(Listener, 1);
    li->id = next_listener++;
    li->f = f;
    li->data = data;
    listeners = g_list_append(listeners, li);
    return li->id;
}

void
addrbook_disconnect_changed(guint id)
{
    GList *l;
    for (l = listeners; l; l = l->next)
        if (((Listener *) l->data)->id == id) {
            g_free(l->data);
            listeners = g_list_delete_link(listeners, l);
            return;
        }
}

/* ====================================================================
 * Archivos
 * ==================================================================== */

/* «Nombre <dirección>» -> nombre y dirección */
static void
parse_line(const char *line, char **name, char **email)
{
    InternetAddressList *l = internet_address_list_parse(NULL, line);
    InternetAddress     *ia = (l && internet_address_list_length(l))
                              ? internet_address_list_get_address(l, 0) : NULL;
    *name = *email = NULL;
    if (ia && INTERNET_ADDRESS_IS_MAILBOX(ia)) {
        const char *n = internet_address_get_name(ia);
        *email = g_strdup(internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(ia)));
        *name = (n && *n) ? g_strdup(n) : NULL;
    }
    if (l)
        g_object_unref(l);
}

static void
load_known(void)
{
    char  *path = data_path("direcciones"), *data = NULL;
    char **lines;
    int    i;

    if (g_file_get_contents(path, &data, NULL, NULL)) {
        lines = g_strsplit(data, "\n", -1);
        for (i = 0; lines[i]; i++) {
            char *name, *email;
            if (!*g_strstrip(lines[i]))
                continue;
            parse_line(lines[i], &name, &email);
            if (email && strchr(email, '@')) {
                Addr *a = g_new0(Addr, 1);
                a->name = name;
                a->email = email;
                g_hash_table_replace(known, key_of(email), a);
            } else {
                g_free(name);
                g_free(email);
            }
        }
        g_strfreev(lines);
        g_free(data);
    }
    g_free(path);
}

static gint
cmp_addr(gconstpointer pa, gconstpointer pb)
{
    const Addr *a = *(Addr * const *) pa, *b = *(Addr * const *) pb;
    return g_utf8_collate(a->name ? a->name : a->email, b->name ? b->name : b->email);
}

static GPtrArray *
sorted_values(GHashTable *h)
{
    GPtrArray     *arr = g_ptr_array_new();
    GHashTableIter it;
    gpointer       v;
    g_hash_table_iter_init(&it, h);
    while (g_hash_table_iter_next(&it, NULL, &v))
        g_ptr_array_add(arr, v);
    g_ptr_array_sort(arr, cmp_addr);
    return arr;
}

static gboolean
save_known(gpointer unused)
{
    GPtrArray *arr = sorted_values(known);
    GString   *s = g_string_new(NULL);
    char      *path = data_path("direcciones"), *dir = g_path_get_dirname(path);
    guint      i;

    for (i = 0; i < arr->len; i++) {
        Addr *a = arr->pdata[i];
        char *f = format_addr(a->name, a->email);
        g_string_append_printf(s, "%s\n", f);
        g_free(f);
    }
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(path, s->str, s->len, NULL);
    g_string_free(s, TRUE);
    g_ptr_array_free(arr, TRUE);
    g_free(path);
    g_free(dir);
    known_dirty = FALSE;
    save_known_id = 0;
    return FALSE;
}

static void
load_book(void)
{
    GKeyFile *kf = g_key_file_new();
    char     *path = data_path("libreta");
    char    **grps;
    int       i;

    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        grps = g_key_file_get_groups(kf, NULL);
        for (i = 0; grps[i]; i++) {
            if (g_str_has_prefix(grps[i], "contacto")) {
                Addr *a = g_new0(Addr, 1);
                a->name = g_key_file_get_string(kf, grps[i], "nombre", NULL);
                a->email = g_key_file_get_string(kf, grps[i], "correo", NULL);
                if (a->email && *a->email)
                    g_hash_table_replace(contacts, key_of(a->email), a);
                else
                    addr_free(a);
            } else if (g_str_has_prefix(grps[i], "grupo")) {
                Group *g = g_new0(Group, 1);
                char **m = g_key_file_get_string_list(kf, grps[i], "miembros", NULL, NULL);
                int    k;
                g->name = g_key_file_get_string(kf, grps[i], "nombre", NULL);
                g->members = g_ptr_array_new_with_free_func(g_free);
                for (k = 0; m && m[k]; k++)
                    if (*m[k])
                        g_ptr_array_add(g->members, g_strdup(m[k]));
                g_strfreev(m);
                if (g->name && *g->name)
                    g_ptr_array_add(groups, g);
                else
                    group_free(g);
            }
        }
        g_strfreev(grps);
    }
    g_key_file_free(kf);
    g_free(path);
}

static gint
cmp_group(gconstpointer pa, gconstpointer pb)
{
    return g_utf8_collate((*(Group * const *) pa)->name, (*(Group * const *) pb)->name);
}

static void
save_book(void)
{
    GKeyFile  *kf = g_key_file_new();
    GPtrArray *arr = sorted_values(contacts);
    char      *path = data_path("libreta"), *dir = g_path_get_dirname(path), *data;
    guint      i;

    g_key_file_set_comment(kf, NULL, NULL,
                           " Libreta de direcciones de PelicanMail: contactos y grupos", NULL);
    for (i = 0; i < arr->len; i++) {
        Addr *a = arr->pdata[i];
        char  g[32];
        g_snprintf(g, sizeof g, "contacto %u", i + 1);
        g_key_file_set_string(kf, g, "nombre", a->name ? a->name : "");
        g_key_file_set_string(kf, g, "correo", a->email);
    }
    g_ptr_array_sort(groups, cmp_group);
    for (i = 0; i < groups->len; i++) {
        Group *gr = groups->pdata[i];
        char   g[32];
        g_snprintf(g, sizeof g, "grupo %u", i + 1);
        g_key_file_set_string(kf, g, "nombre", gr->name);
        g_key_file_set_string_list(kf, g, "miembros", (const char * const *) gr->members->pdata,
                                   gr->members->len);
    }
    data = g_key_file_to_data(kf, NULL, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(path, data, -1, NULL);
    g_free(data);
    g_ptr_array_free(arr, TRUE);
    g_key_file_free(kf);
    g_free(path);
    g_free(dir);
}

/* ====================================================================
 * Modelo para autocompletar
 * ==================================================================== */

static char *
search_text(const char *a, const char *b)
{
    char *j = g_strconcat(a ? a : "", " ", b ? b : "", NULL);
    char *f = g_utf8_casefold(j, -1);
    g_free(j);
    return f;
}

static char *
group_addresses_full(Group *g, gboolean names)
{
    GString *s = g_string_new(NULL);
    guint    i;
    for (i = 0; i < g->members->len; i++) {
        const char *e = g->members->pdata[i];
        char       *k = key_of(e);
        Addr       *c = g_hash_table_lookup(contacts, k);
        char       *f = format_addr(names && c ? c->name : NULL, e);
        g_string_append_printf(s, "%s%s", s->len ? ", " : "", f);
        g_free(f);
        g_free(k);
    }
    return g_string_free(s, FALSE);
}

static char *
group_addresses(Group *g)
{
    return group_addresses_full(g, TRUE);
}

static void
store_add_addr(Addr *a, int kind)
{
    char *ins = format_addr(a->name, a->email);
    char *mk = a->name && *a->name
               ? g_markup_printf_escaped(kind == K_CONTACT ? "<b>%s</b>  <small>%s</small>"
                                                           : "%s  <small>%s</small>",
                                         a->name, a->email)
               : g_markup_printf_escaped(kind == K_CONTACT ? "<b>%s</b>" : "%s", a->email);
    char *srch = search_text(a->name, a->email);
    gtk_list_store_insert_with_values(comp_store, NULL, -1,
        C_ICON, kind == K_CONTACT ? icon_get(ICON_CONTACT) : NULL,
        C_MARKUP, mk, C_INSERT, ins, C_SEARCH, srch, C_KIND, kind, -1);
    g_free(ins); g_free(mk); g_free(srch);
}

static void
rebuild_store(void)
{
    GPtrArray *arr;
    guint      i;

    if (!comp_store)
        return;
    gtk_list_store_clear(comp_store);
    for (i = 0; i < groups->len; i++) {
        Group *g = groups->pdata[i];
        char  *ins = group_addresses(g);
        char  *mk = g_markup_printf_escaped("<b>%s</b>  <small>(%s)</small>", g->name,
                                            ins);
        char  *srch = search_text(g->name, NULL);
        gtk_list_store_insert_with_values(comp_store, NULL, -1, C_ICON, icon_get(ICON_GROUP),
                                          C_MARKUP, mk, C_INSERT, ins, C_SEARCH, srch,
                                          C_KIND, K_GROUP, -1);
        g_free(ins); g_free(mk); g_free(srch);
    }
    arr = sorted_values(contacts);
    for (i = 0; i < arr->len; i++)
        store_add_addr(arr->pdata[i], K_CONTACT);
    g_ptr_array_free(arr, TRUE);
    arr = sorted_values(known);
    for (i = 0; i < arr->len; i++) {
        Addr *a = arr->pdata[i];
        char *k = key_of(a->email);
        if (!g_hash_table_contains(contacts, k))
            store_add_addr(a, K_KNOWN);
        g_free(k);
    }
    g_ptr_array_free(arr, TRUE);
}

static void
book_changed(void)
{
    save_book();
    rebuild_store();
    notify_changed();
}

/* ====================================================================
 * API: datos
 * ==================================================================== */

void
addrbook_init(void)
{
    if (known)
        return;
    known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify) addr_free);
    contacts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                     (GDestroyNotify) addr_free);
    groups = g_ptr_array_new_with_free_func((GDestroyNotify) group_free);
    load_known();
    load_book();
}

void
addrbook_flush(void)
{
    if (known_dirty) {
        if (save_known_id)
            g_source_remove(save_known_id);
        save_known(NULL);
    }
}

void
addrbook_learn(const char *name, const char *email)
{
    char *k;
    Addr *a;

    addrbook_init();
    if (!email || !strchr(email, '@') || strchr(email, ' ') || is_own(email))
        return;
    k = key_of(email);
    a = g_hash_table_lookup(known, k);
    if (a) {
        if (name && *name && !a->name) {   /* ahora sabemos el nombre */
            a->name = g_strdup(name);
            known_dirty = TRUE;
        }
        g_free(k);
    } else {
        a = g_new0(Addr, 1);
        a->name = (name && *name) ? g_strdup(name) : NULL;
        a->email = g_strdup(email);
        g_hash_table_insert(known, k, a);
        known_dirty = TRUE;
        if (comp_store && !g_hash_table_contains(contacts, k))
            store_add_addr(a, K_KNOWN);
    }
    if (known_dirty && !save_known_id)
        save_known_id = g_timeout_add_seconds(5, save_known, NULL);
}

void
addrbook_learn_list(InternetAddressList *l)
{
    int i, n = l ? internet_address_list_length(l) : 0;
    for (i = 0; i < n; i++) {
        InternetAddress *ia = internet_address_list_get_address(l, i);
        if (INTERNET_ADDRESS_IS_MAILBOX(ia))
            addrbook_learn(internet_address_get_name(ia),
                           internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(ia)));
        else if (INTERNET_ADDRESS_IS_GROUP(ia))
            addrbook_learn_list(internet_address_group_get_members(INTERNET_ADDRESS_GROUP(ia)));
    }
}

gboolean
addrbook_has(const char *email)
{
    char    *k;
    gboolean r;
    addrbook_init();
    if (!email)
        return FALSE;
    k = key_of(email);
    r = g_hash_table_contains(contacts, k);
    g_free(k);
    return r;
}

const char *
addrbook_name_for(const char *email)
{
    char *k;
    Addr *a;
    addrbook_init();
    if (!email)
        return NULL;
    k = key_of(email);
    a = g_hash_table_lookup(contacts, k);
    g_free(k);
    return a && a->name && *a->name ? a->name : NULL;
}

void
addrbook_set_contact(const char *old_email, const char *name, const char *email)
{
    Addr *a = g_new0(Addr, 1);

    addrbook_init();
    if (old_email && g_ascii_strcasecmp(old_email, email)) {
        char *ok = key_of(old_email);
        guint i, j;
        g_hash_table_remove(contacts, ok);
        g_free(ok);
        /* la dirección cambió: actualizarla en los grupos */
        for (i = 0; i < groups->len; i++) {
            Group *g = groups->pdata[i];
            for (j = 0; j < g->members->len; j++)
                if (!g_ascii_strcasecmp(g->members->pdata[j], old_email)) {
                    g_free(g->members->pdata[j]);
                    g->members->pdata[j] = g_strdup(email);
                }
        }
    }
    a->name = (name && *name) ? g_strdup(name) : NULL;
    a->email = g_strdup(email);
    g_hash_table_replace(contacts, key_of(email), a);
    addrbook_learn(name, email);
    book_changed();
}

void
addrbook_remove_contact(const char *email)
{
    char *k = key_of(email);
    g_hash_table_remove(contacts, k);
    g_free(k);
    book_changed();
}

/* ====================================================================
 * Diálogo «Agregar a la libreta» / «Editar contacto»
 * ==================================================================== */

static gboolean
contact_dialog(GtkWindow *parent, const char *title, const char *ok, const char *name,
               const char *email, const char *old_email)
{
    GtkWidget *d, *table, *ename, *email_e, *l, *hint;
    gboolean   done = FALSE, added = FALSE;

    d = gtk_dialog_new_with_buttons(title, parent, GTK_DIALOG_MODAL,
                                    GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                    ok, GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    gtk_window_set_resizable(GTK_WINDOW(d), FALSE);
    table = gtk_table_new(3, 3, FALSE);
    gtk_container_set_border_width(GTK_CONTAINER(table), 10);
    gtk_table_set_row_spacings(GTK_TABLE(table), 6);
    gtk_table_set_col_spacings(GTK_TABLE(table), 8);
    gtk_table_attach(GTK_TABLE(table), gtk_image_new_from_pixbuf(icon_get(ICON_CONTACT_ADD)),
                     0, 1, 0, 2, GTK_FILL, GTK_FILL, 4, 0);
    ename = gtk_entry_new();
    email_e = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(ename), 32);
    gtk_entry_set_activates_default(GTK_ENTRY(ename), TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(email_e), TRUE);
    gtk_entry_set_text(GTK_ENTRY(ename), name ? name : "");
    gtk_entry_set_text(GTK_ENTRY(email_e), email ? email : "");
    l = gtk_label_new_with_mnemonic(_("_Name:"));
    gtk_misc_set_alignment(GTK_MISC(l), 1, 0.5);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), ename);
    gtk_table_attach(GTK_TABLE(table), l, 1, 2, 0, 1, GTK_FILL, GTK_FILL, 0, 0);
    gtk_table_attach(GTK_TABLE(table), ename, 2, 3, 0, 1, GTK_EXPAND | GTK_FILL, GTK_FILL, 0, 0);
    l = gtk_label_new_with_mnemonic(_("_Email:"));
    gtk_misc_set_alignment(GTK_MISC(l), 1, 0.5);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), email_e);
    gtk_table_attach(GTK_TABLE(table), l, 1, 2, 1, 2, GTK_FILL, GTK_FILL, 0, 0);
    gtk_table_attach(GTK_TABLE(table), email_e, 2, 3, 1, 2, GTK_EXPAND | GTK_FILL, GTK_FILL,
                     0, 0);
    hint = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(hint), 0, 0.5);
    gtk_table_attach(GTK_TABLE(table), hint, 1, 3, 2, 3, GTK_FILL, GTK_FILL, 0, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))), table,
                       TRUE, TRUE, 0);
    gtk_widget_show_all(d);
    /* el cursor en el nombre, al final de lo que ya hay */
    gtk_widget_grab_focus(ename);
    gtk_editable_set_position(GTK_EDITABLE(ename), -1);

    while (!done) {
        if (gtk_dialog_run(GTK_DIALOG(d)) != GTK_RESPONSE_ACCEPT) {
            done = TRUE;
        } else {
            char *n = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(ename))));
            char *e = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(email_e))));
            if (!strchr(e, '@') || strchr(e, ' ')) {
                char *m = g_markup_printf_escaped("<span foreground='#B00000'>%s</span>",
                                                  _("Write a valid email address."));
                gtk_label_set_markup(GTK_LABEL(hint), m);
                g_free(m);
                gtk_widget_grab_focus(email_e);
            } else {
                addrbook_set_contact(old_email, n, e);
                added = done = TRUE;
            }
            g_free(n);
            g_free(e);
        }
    }
    gtk_widget_destroy(d);
    return added;
}

gboolean
addrbook_add_dialog(GtkWindow *parent, const char *name, const char *email)
{
    addrbook_init();
    return contact_dialog(parent, _("Add to Address Book"), _("_Add"), name, email, NULL);
}

/* ====================================================================
 * Autocompletar
 * ==================================================================== */

static GtkListStore *
completion_store(void)
{
    addrbook_init();
    if (!comp_store) {
        comp_store = gtk_list_store_new(C_N, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING,
                                        G_TYPE_STRING, G_TYPE_INT);
        rebuild_store();
    }
    return comp_store;
}

/* Lo que se está escribiendo: lo que sigue a la última coma */
static const char *
last_token(const char *text)
{
    const char *p = strrchr(text, ',');
    p = p ? p + 1 : text;
    while (*p == ' ')
        p++;
    return p;
}

static gboolean
completion_match(GtkEntryCompletion *comp, const char *key, GtkTreeIter *it, gpointer data)
{
    GtkWidget  *entry = gtk_entry_completion_get_entry(comp);
    const char *tok = last_token(gtk_entry_get_text(GTK_ENTRY(entry)));
    char       *s, *ft;
    gboolean    r;

    if (g_utf8_strlen(tok, -1) < 2)
        return FALSE;
    gtk_tree_model_get(gtk_entry_completion_get_model(comp), it, C_SEARCH, &s, -1);
    ft = g_utf8_casefold(tok, -1);
    r = s && strstr(s, ft) != NULL;   /* coincide con nombre o dirección */
    g_free(s);
    g_free(ft);
    return r;
}

static gboolean
completion_selected(GtkEntryCompletion *comp, GtkTreeModel *m, GtkTreeIter *it, gpointer data)
{
    GtkWidget  *entry = gtk_entry_completion_get_entry(comp);
    const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
    const char *tok = last_token(text);
    char       *ins, *head, *n;

    gtk_tree_model_get(m, it, C_INSERT, &ins, -1);
    head = g_strndup(text, tok - text);
    n = g_strconcat(head, ins, ", ", NULL);
    gtk_entry_set_text(GTK_ENTRY(entry), n);
    gtk_editable_set_position(GTK_EDITABLE(entry), -1);
    g_free(ins); g_free(head); g_free(n);
    return TRUE;
}

void
addrbook_attach_completion(GtkWidget *entry)
{
    GtkEntryCompletion *comp = gtk_entry_completion_new();
    GtkCellRenderer    *r;

    gtk_entry_completion_set_model(comp, GTK_TREE_MODEL(completion_store()));
    r = gtk_cell_renderer_pixbuf_new();
    g_object_set(r, "width", 20, NULL);
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(comp), r, FALSE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(comp), r, "pixbuf", C_ICON);
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, "width-chars", 50, NULL);
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(comp), r, TRUE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(comp), r, "markup", C_MARKUP);
    gtk_entry_completion_set_match_func(comp, completion_match, NULL, NULL);
    gtk_entry_completion_set_minimum_key_length(comp, 2);
    g_signal_connect(comp, "match-selected", G_CALLBACK(completion_selected), NULL);
    gtk_entry_set_completion(GTK_ENTRY(entry), comp);
    g_object_unref(comp);
}

/* ====================================================================
 * Grupos
 * ==================================================================== */

enum { M_ON, M_NAME, M_EMAIL, M_N };

static void
on_member_toggled(GtkCellRendererToggle *r, char *path, GtkListStore *st)
{
    GtkTreeIter it;
    gboolean    on;
    if (gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(st), &it, path)) {
        gtk_tree_model_get(GTK_TREE_MODEL(st), &it, M_ON, &on, -1);
        gtk_list_store_set(st, &it, M_ON, !on, -1);
    }
}

typedef struct {
    GtkListStore *st;
    GtkWidget    *entry;
} AddMember;

static void
on_add_member(GtkWidget *w, AddMember *am)
{
    const char *t = gtk_entry_get_text(GTK_ENTRY(am->entry));
    char       *name, *email;
    parse_line(t, &name, &email);
    if (email && strchr(email, '@')) {
        gtk_list_store_insert_with_values(am->st, NULL, 0, M_ON, TRUE,
                                          M_NAME, name ? name : "", M_EMAIL, email, -1);
        gtk_entry_set_text(GTK_ENTRY(am->entry), "");
    }
    g_free(name);
    g_free(email);
}

/* Crear (g == NULL) o editar un grupo */
static gboolean
group_dialog(GtkWindow *parent, Group *g)
{
    GtkWidget         *d, *vb, *hb, *name_e, *tv, *sw, *l, *add_e, *add_b;
    GtkListStore      *st = gtk_list_store_new(M_N, G_TYPE_BOOLEAN, G_TYPE_STRING,
                                               G_TYPE_STRING);
    GtkCellRenderer   *r;
    GPtrArray         *arr;
    GHashTable        *in = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    AddMember          am;
    guint              i;
    gboolean           saved = FALSE;

    d = gtk_dialog_new_with_buttons(g ? _("Edit Group") : _("New Group"), parent,
                                    GTK_DIALOG_MODAL, GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                    GTK_STOCK_SAVE, GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    gtk_window_set_default_size(GTK_WINDOW(d), 440, 420);
    vb = gtk_vbox_new(FALSE, 6);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
    hb = gtk_hbox_new(FALSE, 6);
    gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_pixbuf(icon_get(ICON_GROUP)),
                       FALSE, FALSE, 0);
    l = gtk_label_new_with_mnemonic(_("Group _name:"));
    name_e = gtk_entry_new();
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), name_e);
    gtk_entry_set_text(GTK_ENTRY(name_e), g ? g->name : "");
    gtk_box_pack_start(GTK_BOX(hb), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), name_e, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vb), hb, FALSE, FALSE, 0);
    l = gtk_label_new(_("Check the contacts that belong to the group:"));
    gtk_misc_set_alignment(GTK_MISC(l), 0, 0.5);
    gtk_box_pack_start(GTK_BOX(vb), l, FALSE, FALSE, 0);

    /* primero los miembros actuales, después el resto de los contactos */
    for (i = 0; g && i < g->members->len; i++) {
        const char *e = g->members->pdata[i];
        const char *n = addrbook_name_for(e);
        gtk_list_store_insert_with_values(st, NULL, -1, M_ON, TRUE, M_NAME, n ? n : "",
                                          M_EMAIL, e, -1);
        g_hash_table_add(in, key_of(e));
    }
    arr = sorted_values(contacts);
    for (i = 0; i < arr->len; i++) {
        Addr *a = arr->pdata[i];
        char *k = key_of(a->email);
        if (!g_hash_table_contains(in, k))
            gtk_list_store_insert_with_values(st, NULL, -1, M_ON, FALSE,
                                              M_NAME, a->name ? a->name : "",
                                              M_EMAIL, a->email, -1);
        g_free(k);
    }
    g_ptr_array_free(arr, TRUE);
    g_hash_table_destroy(in);

    tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st));
    r = gtk_cell_renderer_toggle_new();
    g_signal_connect(r, "toggled", G_CALLBACK(on_member_toggled), st);
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, "", r,
                                                "active", M_ON, NULL);
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, _("Name"),
        gtk_cell_renderer_text_new(), "text", M_NAME, NULL);
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tv), -1, _("Email"),
        gtk_cell_renderer_text_new(), "text", M_EMAIL, NULL);
    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), tv);
    gtk_box_pack_start(GTK_BOX(vb), sw, TRUE, TRUE, 0);

    /* agregar una dirección que no está en la libreta */
    hb = gtk_hbox_new(FALSE, 6);
    add_e = gtk_entry_new();
    addrbook_attach_completion(add_e);
    gtk_widget_set_tooltip_text(add_e, _("Another address for the group (it does not need "
                                         "to be in the address book)"));
    add_b = gtk_button_new_from_stock(GTK_STOCK_ADD);
    am.st = st;
    am.entry = add_e;
    g_signal_connect(add_b, "clicked", G_CALLBACK(on_add_member), &am);
    gtk_box_pack_start(GTK_BOX(hb), add_e, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), add_b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), hb, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))), vb, TRUE, TRUE, 0);
    gtk_widget_show_all(d);
    gtk_widget_grab_focus(name_e);

    while (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        char       *name = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(name_e))));
        GtkTreeIter it;
        gboolean    valid;
        GPtrArray  *mem;

        if (!*name) {
            g_free(name);
            gtk_widget_grab_focus(name_e);
            continue;
        }
        mem = g_ptr_array_new_with_free_func(g_free);
        valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(st), &it);
        while (valid) {
            gboolean on;
            char    *e;
            gtk_tree_model_get(GTK_TREE_MODEL(st), &it, M_ON, &on, M_EMAIL, &e, -1);
            if (on)
                g_ptr_array_add(mem, e);
            else
                g_free(e);
            valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(st), &it);
        }
        if (!g) {
            g = g_new0(Group, 1);
            g_ptr_array_add(groups, g);
        } else {
            g_free(g->name);
            g_ptr_array_free(g->members, TRUE);
        }
        g->name = name;
        g->members = mem;
        book_changed();
        saved = TRUE;
        break;
    }
    gtk_widget_destroy(d);
    g_object_unref(st);
    return saved;
}

/* ====================================================================
 * Ventana de la libreta
 * ==================================================================== */

enum { B_ICON, B_NAME, B_DETAIL, B_KIND, B_KEY, B_N };   /* B_KEY: dirección o grupo */
enum { N_NAME, N_EMAIL, N_INBOOK, N_N };

typedef struct {
    GtkWidget          *win, *book_view, *known_view, *search, *notebook, *known_label;
    GtkToolItem        *add_btn;
    GtkTreeViewColumn  *plus_col;
    GtkListStore       *book, *knownst;
    GtkTreeModel       *book_filter, *known_filter;
    AbPickFunc          pick;
    gpointer            pick_data;
    guint               listener;
} AbWin;

static void
fill_book(AbWin *w)
{
    GPtrArray *arr;
    guint      i;
    char      *lbl;

    gtk_list_store_clear(w->book);
    for (i = 0; i < groups->len; i++) {
        Group *g = groups->pdata[i];
        char  *det = g_strdup_printf(ngettext("%u member", "%u members", g->members->len),
                                     g->members->len);
        gtk_list_store_insert_with_values(w->book, NULL, -1, B_ICON, icon_get(ICON_GROUP),
                                          B_NAME, g->name, B_DETAIL, det, B_KIND, K_GROUP,
                                          B_KEY, g->name, -1);
        g_free(det);
    }
    arr = sorted_values(contacts);
    for (i = 0; i < arr->len; i++) {
        Addr *a = arr->pdata[i];
        gtk_list_store_insert_with_values(w->book, NULL, -1, B_ICON, icon_get(ICON_CONTACT),
                                          B_NAME, a->name ? a->name : "",
                                          B_DETAIL, a->email, B_KIND, K_CONTACT,
                                          B_KEY, a->email, -1);
    }
    g_ptr_array_free(arr, TRUE);

    gtk_list_store_clear(w->knownst);
    arr = sorted_values(known);
    for (i = 0; i < arr->len; i++) {
        Addr *a = arr->pdata[i];
        char *k = key_of(a->email);
        gtk_list_store_insert_with_values(w->knownst, NULL, -1, N_NAME, a->name ? a->name : "",
                                          N_EMAIL, a->email,
                                          N_INBOOK, g_hash_table_contains(contacts, k), -1);
        g_free(k);
    }
    lbl = g_strdup_printf(_("All Known Addresses (%u)"), arr->len);
    gtk_label_set_text(GTK_LABEL(w->known_label), lbl);
    g_free(lbl);
    g_ptr_array_free(arr, TRUE);
}

static void
on_book_changed(gpointer data)
{
    fill_book(data);
}

static gboolean
filter_visible(GtkTreeModel *m, GtkTreeIter *it, gpointer data)
{
    AbWin      *w = data;
    const char *q = gtk_entry_get_text(GTK_ENTRY(w->search));
    char       *a, *b, *s, *fq;
    gboolean    r;
    int         c1 = (m == GTK_TREE_MODEL(w->book)) ? B_NAME : N_NAME;
    int         c2 = (m == GTK_TREE_MODEL(w->book)) ? B_DETAIL : N_EMAIL;

    if (!*q)
        return TRUE;
    gtk_tree_model_get(m, it, c1, &a, c2, &b, -1);
    s = search_text(a, b);
    fq = g_utf8_casefold(q, -1);
    r = strstr(s, fq) != NULL;
    g_free(a); g_free(b); g_free(s); g_free(fq);
    return r;
}

static void
on_search_changed(GtkEntry *e, AbWin *w)
{
    gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(w->book_filter));
    gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(w->known_filter));
}

static gboolean
on_known_tab(AbWin *w)
{
    return gtk_notebook_get_current_page(GTK_NOTEBOOK(w->notebook)) == 1;
}

/* Direcciones de las filas seleccionadas, listas para un campo Para;
 * sin names, solo las direcciones de correo */
static char *
selected_addresses_full(AbWin *w, gboolean names)
{
    GtkTreeView  *tv = GTK_TREE_VIEW(on_known_tab(w) ? w->known_view : w->book_view);
    GtkTreeModel *m;
    GList        *rows = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(tv),
                                                              &m), *l;
    GString      *s = g_string_new(NULL);

    for (l = rows; l; l = l->next) {
        GtkTreeIter it;
        char       *part = NULL;
        if (!gtk_tree_model_get_iter(m, &it, l->data))
            continue;
        if (on_known_tab(w)) {
            char *n, *e;
            gtk_tree_model_get(m, &it, N_NAME, &n, N_EMAIL, &e, -1);
            part = format_addr(names ? n : NULL, e);
            g_free(n); g_free(e);
        } else {
            int   kind;
            char *key, *n;
            gtk_tree_model_get(m, &it, B_KIND, &kind, B_KEY, &key, B_NAME, &n, -1);
            if (kind == K_GROUP) {
                guint i;
                for (i = 0; i < groups->len; i++)
                    if (!g_strcmp0(((Group *) groups->pdata[i])->name, key))
                        part = group_addresses_full(groups->pdata[i], names);
            } else {
                part = format_addr(names ? n : NULL, key);
            }
            g_free(key); g_free(n);
        }
        if (part && *part)
            g_string_append_printf(s, "%s%s", s->len ? ", " : "", part);
        g_free(part);
    }
    g_list_free_full(rows, (GDestroyNotify) gtk_tree_path_free);
    return g_string_free(s, FALSE);
}

static char *
selected_addresses(AbWin *w)
{
    return selected_addresses_full(w, TRUE);
}

static gboolean
first_row(AbWin *w, GtkTreeView *tv, GtkTreeIter *it)
{
    GtkTreeModel *m;
    GList        *rows = gtk_tree_selection_get_selected_rows(gtk_tree_view_get_selection(tv),
                                                              &m);
    gboolean      ok = rows && gtk_tree_model_get_iter(m, it, rows->data);
    g_list_free_full(rows, (GDestroyNotify) gtk_tree_path_free);
    return ok;
}

static void
on_new_contact(GtkWidget *b, AbWin *w)
{
    contact_dialog(GTK_WINDOW(w->win), _("New Contact"), _("_Add"), NULL, NULL, NULL);
}

static void
on_new_group(GtkWidget *b, AbWin *w)
{
    group_dialog(GTK_WINDOW(w->win), NULL);
}

static void
on_edit(GtkWidget *b, AbWin *w)
{
    GtkTreeIter it;
    GtkTreeModel *m;

    if (on_known_tab(w)) {
        char *n, *e;
        if (!first_row(w, GTK_TREE_VIEW(w->known_view), &it))
            return;
        m = gtk_tree_view_get_model(GTK_TREE_VIEW(w->known_view));
        gtk_tree_model_get(m, &it, N_NAME, &n, N_EMAIL, &e, -1);
        addrbook_add_dialog(GTK_WINDOW(w->win), n, e);
        g_free(n); g_free(e);
        return;
    }
    if (!first_row(w, GTK_TREE_VIEW(w->book_view), &it))
        return;
    m = gtk_tree_view_get_model(GTK_TREE_VIEW(w->book_view));
    {
        int   kind;
        char *key, *n;
        gtk_tree_model_get(m, &it, B_KIND, &kind, B_KEY, &key, B_NAME, &n, -1);
        if (kind == K_GROUP) {
            guint i;
            for (i = 0; i < groups->len; i++)
                if (!g_strcmp0(((Group *) groups->pdata[i])->name, key)) {
                    group_dialog(GTK_WINDOW(w->win), groups->pdata[i]);
                    break;
                }
        } else {
            contact_dialog(GTK_WINDOW(w->win), _("Edit Contact"), GTK_STOCK_SAVE, n, key, key);
        }
        g_free(key); g_free(n);
    }
}

static void
on_delete(GtkWidget *b, AbWin *w)
{
    GtkTreeModel *m;
    GList        *rows, *l;
    GPtrArray    *mails = g_ptr_array_new_with_free_func(g_free);
    GPtrArray    *grps = g_ptr_array_new_with_free_func(g_free);
    GtkWidget    *d;
    gint          r;
    guint         i, j;

    if (on_known_tab(w))
        return;   /* las conocidas no se borran: se vuelven a juntar solas */
    rows = gtk_tree_selection_get_selected_rows(
               gtk_tree_view_get_selection(GTK_TREE_VIEW(w->book_view)), &m);
    for (l = rows; l; l = l->next) {
        GtkTreeIter it;
        int         kind;
        char       *key;
        if (!gtk_tree_model_get_iter(m, &it, l->data))
            continue;
        gtk_tree_model_get(m, &it, B_KIND, &kind, B_KEY, &key, -1);
        g_ptr_array_add(kind == K_GROUP ? grps : mails, key);
    }
    g_list_free_full(rows, (GDestroyNotify) gtk_tree_path_free);
    if (!mails->len && !grps->len)
        goto out;
    d = gtk_message_dialog_new(GTK_WINDOW(w->win), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                               GTK_BUTTONS_NONE, "%s",
                               _("Delete the selected contacts and groups from the address "
                                 "book?"));
    gtk_dialog_add_buttons(GTK_DIALOG(d), GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                           GTK_STOCK_DELETE, GTK_RESPONSE_ACCEPT, NULL);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    if (r != GTK_RESPONSE_ACCEPT)
        goto out;
    for (i = 0; i < mails->len; i++) {
        char *k = key_of(mails->pdata[i]);
        g_hash_table_remove(contacts, k);
        g_free(k);
    }
    for (i = 0; i < grps->len; i++)
        for (j = 0; j < groups->len; j++)
            if (!g_strcmp0(((Group *) groups->pdata[j])->name, grps->pdata[i])) {
                g_ptr_array_remove_index(groups, j);
                break;
            }
    book_changed();
out:
    g_ptr_array_free(mails, TRUE);
    g_ptr_array_free(grps, TRUE);
}

static void
on_write(GtkWidget *b, AbWin *w)
{
    char *addrs = selected_addresses(w);
    if (*addrs && write_func)
        write_func(addrs, write_data);
    g_free(addrs);
}

static void
do_pick(AbWin *w, AbField f)
{
    char *addrs = selected_addresses(w);
    if (*addrs && w->pick)
        w->pick(f, addrs, w->pick_data);
    g_free(addrs);
}

static void on_pick_to(GtkWidget *b, AbWin *w)  { do_pick(w, AB_TO); }
static void on_pick_cc(GtkWidget *b, AbWin *w)  { do_pick(w, AB_CC); }
static void on_pick_bcc(GtkWidget *b, AbWin *w) { do_pick(w, AB_BCC); }

static void
on_row_activated(GtkTreeView *tv, GtkTreePath *p, GtkTreeViewColumn *c, AbWin *w)
{
    if (w->pick)
        do_pick(w, AB_TO);
    else
        on_edit(NULL, w);
}

static gboolean
on_key(GtkWidget *wid, GdkEventKey *ev, AbWin *w)
{
    if ((ev->keyval == GDK_KEY_Delete || ev->keyval == GDK_KEY_KP_Delete) &&
        !gtk_widget_has_focus(w->search)) {
        on_delete(NULL, w);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Escape) {
        gtk_widget_destroy(w->win);
        return TRUE;
    }
    return FALSE;
}

static void
on_win_destroy(GtkWidget *wid, AbWin *w)
{
    addrbook_disconnect_changed(w->listener);
    g_object_unref(w->book);
    g_object_unref(w->knownst);
    g_free(w);
}

void
addrbook_set_write_func(AbWriteFunc f, gpointer data)
{
    write_func = f;
    write_data = data;
}

static GtkToolItem *
tool(GtkWidget *tb, GdkPixbuf *pb, const char *stock, const char *label, const char *tip,
     GCallback cb, AbWin *w)
{
    GtkToolItem *it = pb ? gtk_tool_button_new(gtk_image_new_from_pixbuf(pb), label)
                         : gtk_tool_button_new_from_stock(stock);
    if (!pb)
        gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), label);
    gtk_tool_item_set_is_important(it, TRUE);
    if (tip)
        gtk_widget_set_tooltip_text(GTK_WIDGET(it), tip);
    g_signal_connect(it, "clicked", cb, w);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), it, -1);
    return it;
}

static void
known_icon_cell(GtkTreeViewColumn *c, GtkCellRenderer *r, GtkTreeModel *m, GtkTreeIter *it,
                gpointer data)
{
    gboolean in;
    gtk_tree_model_get(m, it, N_INBOOK, &in, -1);
    g_object_set(r, "pixbuf", icon_get(in ? ICON_CONTACT : ICON_CONTACT_ADD), NULL);
}

/* Agrega una dirección conocida: si ya tiene nombre, directo; si no, se
 * pide. Devuelve FALSE si el usuario canceló. */
static gboolean
add_known(AbWin *w, const char *name, const char *email)
{
    if (name && *name) {
        addrbook_set_contact(NULL, name, email);
        return TRUE;
    }
    return contact_dialog(GTK_WINDOW(w->win), _("Add to Address Book"), _("_Add"),
                          name, email, NULL);
}

/* Botón «Agregar a la libreta»: todas las direcciones conocidas elegidas */
static void
on_add_known(GtkWidget *b, AbWin *w)
{
    GtkTreeModel *m;
    GList *rows = gtk_tree_selection_get_selected_rows(
        gtk_tree_view_get_selection(GTK_TREE_VIEW(w->known_view)), &m), *l;
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    GPtrArray *mails = g_ptr_array_new_with_free_func(g_free);
    guint      i;

    /* primero se copian: cada alta rearma la lista */
    for (l = rows; l; l = l->next) {
        GtkTreeIter it;
        char       *n, *e;
        gboolean    in;
        if (!gtk_tree_model_get_iter(m, &it, l->data))
            continue;
        gtk_tree_model_get(m, &it, N_NAME, &n, N_EMAIL, &e, N_INBOOK, &in, -1);
        if (in) {
            g_free(n); g_free(e);
            continue;
        }
        g_ptr_array_add(names, n);
        g_ptr_array_add(mails, e);
    }
    g_list_free_full(rows, (GDestroyNotify) gtk_tree_path_free);
    for (i = 0; i < mails->len; i++)
        add_known(w, names->pdata[i], mails->pdata[i]);   /* cancelar salta esa */
    g_ptr_array_free(names, TRUE);
    g_ptr_array_free(mails, TRUE);
}

/* Clic en el «+» de una fila */
static gboolean
on_known_press(GtkWidget *tv, GdkEventButton *ev, AbWin *w)
{
    GtkTreePath       *p;
    GtkTreeViewColumn *col;
    GtkTreeModel      *m = gtk_tree_view_get_model(GTK_TREE_VIEW(tv));
    GtkTreeIter        it;
    gboolean           done = FALSE;

    if (ev->type != GDK_BUTTON_PRESS || ev->button != 1 ||
        !gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tv), ev->x, ev->y, &p, &col, NULL, NULL))
        return FALSE;
    if (col == w->plus_col && gtk_tree_model_get_iter(m, &it, p)) {
        char    *n, *e;
        gboolean in;
        gtk_tree_model_get(m, &it, N_NAME, &n, N_EMAIL, &e, N_INBOOK, &in, -1);
        if (!in) {
            add_known(w, n, e);
            done = TRUE;
        }
        g_free(n); g_free(e);
    }
    gtk_tree_path_free(p);
    return done;
}

/* ---------- menú del botón derecho ---------- */

static void
copy_selected(AbWin *w, gboolean names)
{
    char *addrs = selected_addresses_full(w, names);
    if (*addrs) {
        gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), addrs, -1);
        gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_PRIMARY), addrs, -1);
    }
    g_free(addrs);
}

static void on_copy_addr(GtkWidget *mi, AbWin *w) { copy_selected(w, FALSE); }
static void on_copy_full(GtkWidget *mi, AbWin *w) { copy_selected(w, TRUE); }

static GtkWidget *
menu_item(GtkWidget *menu, const char *stock, const char *label, GCallback cb, AbWin *w)
{
    GtkWidget *mi;
    if (stock) {
        mi = gtk_image_menu_item_new_with_mnemonic(label);
        gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(mi),
                                      gtk_image_new_from_stock(stock, GTK_ICON_SIZE_MENU));
    } else {
        mi = gtk_menu_item_new_with_mnemonic(label);
    }
    g_signal_connect(mi, "activate", cb, w);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    return mi;
}

static void
menu_sep(GtkWidget *menu)
{
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
}

static gboolean
on_view_press(GtkWidget *tv, GdkEventButton *ev, AbWin *w)
{
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tv));
    GtkTreePath      *p;
    GtkWidget        *menu;
    gboolean          known_tab = tv == w->known_view, can_add = FALSE;

    if (ev->type != GDK_BUTTON_PRESS || ev->button != 3)
        return FALSE;
    if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(tv), ev->x, ev->y, &p, NULL, NULL, NULL))
        return TRUE;
    /* clic sobre una fila no elegida: queda elegida solo esa */
    if (!gtk_tree_selection_path_is_selected(sel, p)) {
        gtk_tree_selection_unselect_all(sel);
        gtk_tree_selection_select_path(sel, p);
    }
    gtk_tree_view_set_cursor(GTK_TREE_VIEW(tv), p, NULL, FALSE);
    gtk_tree_path_free(p);
    gtk_widget_grab_focus(tv);

    if (known_tab) {   /* ¿alguna de las elegidas falta en la libreta? */
        GtkTreeModel *m;
        GList *rows = gtk_tree_selection_get_selected_rows(sel, &m), *l;
        for (l = rows; l && !can_add; l = l->next) {
            GtkTreeIter it;
            gboolean    in = TRUE;
            if (gtk_tree_model_get_iter(m, &it, l->data))
                gtk_tree_model_get(m, &it, N_INBOOK, &in, -1);
            can_add = !in;
        }
        g_list_free_full(rows, (GDestroyNotify) gtk_tree_path_free);
    }

    menu = gtk_menu_new();
    if (w->pick) {
        menu_item(menu, GTK_STOCK_GO_FORWARD, _("Add to _To"), G_CALLBACK(on_pick_to), w);
        menu_item(menu, GTK_STOCK_GO_FORWARD, _("Add to _Cc"), G_CALLBACK(on_pick_cc), w);
        menu_item(menu, GTK_STOCK_GO_FORWARD, _("Add to _Bcc"), G_CALLBACK(on_pick_bcc), w);
    }
    if (write_func)
        menu_item(menu, GTK_STOCK_EDIT, _("_Write a Message"), G_CALLBACK(on_write), w);
    menu_sep(menu);
    menu_item(menu, GTK_STOCK_COPY, _("_Copy Address"), G_CALLBACK(on_copy_addr), w);
    menu_item(menu, NULL, _("Copy with _Name"), G_CALLBACK(on_copy_full), w);
    menu_sep(menu);
    if (known_tab) {
        GtkWidget *mi = menu_item(menu, GTK_STOCK_ADD, _("_Add to Address Book"),
                                  G_CALLBACK(on_add_known), w);
        gtk_widget_set_sensitive(mi, can_add);
    } else {
        menu_item(menu, GTK_STOCK_EDIT, _("_Edit"), G_CALLBACK(on_edit), w);
        menu_item(menu, GTK_STOCK_DELETE, _("_Delete"), G_CALLBACK(on_delete), w);
    }
    gtk_widget_show_all(menu);
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, NULL, NULL, ev->button, ev->time);
    return TRUE;
}

static void
on_tab_switched(GtkNotebook *nb, gpointer page, guint num, AbWin *w)
{
    gtk_widget_set_sensitive(GTK_WIDGET(w->add_btn), num == 1);
}

static GtkWidget *
make_view(GtkTreeModel *model, gboolean book)
{
    GtkWidget         *tv = gtk_tree_view_new_with_model(model), *sw;
    GtkTreeViewColumn *col;
    GtkCellRenderer   *r;

    gtk_tree_view_set_rules_hint(GTK_TREE_VIEW(tv), TRUE);
    gtk_tree_selection_set_mode(gtk_tree_view_get_selection(GTK_TREE_VIEW(tv)),
                                GTK_SELECTION_MULTIPLE);
    if (book) {
        r = gtk_cell_renderer_pixbuf_new();
        col = gtk_tree_view_column_new_with_attributes("", r, "pixbuf", B_ICON, NULL);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
    } else {   /* «+»: agregar a la libreta; contacto: ya está */
        r = gtk_cell_renderer_pixbuf_new();
        col = gtk_tree_view_column_new();
        gtk_tree_view_column_pack_start(col, r, FALSE);
        gtk_tree_view_column_set_cell_data_func(col, r, known_icon_cell, NULL, NULL);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
        g_object_set_data(G_OBJECT(tv), "plus-col", col);
    }
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    col = gtk_tree_view_column_new_with_attributes(_("Name"), r, "text",
                                                   book ? B_NAME : N_NAME, NULL);
    gtk_tree_view_column_set_resizable(col, TRUE);
    gtk_tree_view_column_set_expand(col, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    col = gtk_tree_view_column_new_with_attributes(book ? _("Email / Members") : _("Email"), r,
                                                   "text", book ? B_DETAIL : N_EMAIL, NULL);
    gtk_tree_view_column_set_resizable(col, TRUE);
    gtk_tree_view_column_set_expand(col, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
    gtk_tree_view_set_search_column(GTK_TREE_VIEW(tv), book ? B_NAME : N_NAME);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), tv);
    g_object_set_data(G_OBJECT(sw), "view", tv);
    return sw;
}

void
addrbook_window(GtkWindow *parent, AbPickFunc pick, gpointer pick_data)
{
    AbWin       *w = g_new0(AbWin, 1);
    GtkWidget   *vb, *tb, *sw, *hb, *l;

    addrbook_init();
    w->pick = pick;
    w->pick_data = pick_data;
    w->win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(w->win), _("Address Book"));
    gtk_window_set_default_size(GTK_WINDOW(w->win), 680, 480);
    gtk_window_set_icon(GTK_WINDOW(w->win), icon_get(ICON_CONTACT));
    if (parent && pick) {
        gtk_window_set_transient_for(GTK_WINDOW(w->win), parent);
        gtk_window_set_destroy_with_parent(GTK_WINDOW(w->win), TRUE);
    }
    g_signal_connect(w->win, "destroy", G_CALLBACK(on_win_destroy), w);
    g_signal_connect(w->win, "key-press-event", G_CALLBACK(on_key), w);
    vb = gtk_vbox_new(FALSE, 0);
    gtk_container_add(GTK_CONTAINER(w->win), vb);

    tb = gtk_toolbar_new();
    tool(tb, icon_get(ICON_CONTACT_ADD), NULL, _("New Contact"), NULL,
         G_CALLBACK(on_new_contact), w);
    tool(tb, icon_get(ICON_GROUP), NULL, _("New Group"),
         _("A group of contacts: writing its name in To fills in all its addresses"),
         G_CALLBACK(on_new_group), w);
    w->add_btn = tool(tb, icon_get(ICON_CONTACT_ADD), NULL, _("Add to Address Book"),
                      _("Add the selected known addresses to the address book (Ctrl or "
                        "Shift to select several)"),
                      G_CALLBACK(on_add_known), w);
    tool(tb, NULL, GTK_STOCK_EDIT, _("Edit"), NULL, G_CALLBACK(on_edit), w);
    tool(tb, NULL, GTK_STOCK_DELETE, _("Delete"), NULL, G_CALLBACK(on_delete), w);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    if (pick) {
        tool(tb, NULL, GTK_STOCK_GO_FORWARD, _("To"), _("Add to the To field"),
             G_CALLBACK(on_pick_to), w);
        tool(tb, NULL, GTK_STOCK_GO_FORWARD, _("Cc"), _("Add to the Cc field"),
             G_CALLBACK(on_pick_cc), w);
        tool(tb, NULL, GTK_STOCK_GO_FORWARD, _("Bcc"), _("Add to the Bcc field"),
             G_CALLBACK(on_pick_bcc), w);
    } else {
        tool(tb, NULL, GTK_STOCK_EDIT, _("Write"), _("Write a message to the selected "
                                                     "contacts and groups"),
             G_CALLBACK(on_write), w);
    }
    tbstyle_add(tb);
    gtk_box_pack_start(GTK_BOX(vb), tb, FALSE, FALSE, 0);
    /* buscador en su propia fila (en la barra no entraba) */
    hb = gtk_hbox_new(FALSE, 6);
    gtk_container_set_border_width(GTK_CONTAINER(hb), 4);
    w->search = gtk_entry_new();
    gtk_entry_set_icon_from_stock(GTK_ENTRY(w->search), GTK_ENTRY_ICON_PRIMARY, GTK_STOCK_FIND);
    gtk_widget_set_tooltip_text(w->search, _("Search by name or address"));
    g_signal_connect(w->search, "changed", G_CALLBACK(on_search_changed), w);
    l = gtk_label_new_with_mnemonic(_("_Search:"));
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), w->search);
    gtk_box_pack_start(GTK_BOX(hb), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), w->search, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vb), hb, FALSE, FALSE, 0);

    w->book = gtk_list_store_new(B_N, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING,
                                 G_TYPE_INT, G_TYPE_STRING);
    w->knownst = gtk_list_store_new(N_N, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN);
    w->book_filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(w->book), NULL);
    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(w->book_filter),
                                           filter_visible, w, NULL);
    w->known_filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(w->knownst), NULL);
    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(w->known_filter),
                                           filter_visible, w, NULL);

    w->notebook = gtk_notebook_new();
    gtk_container_set_border_width(GTK_CONTAINER(w->notebook), 4);
    sw = make_view(w->book_filter, TRUE);
    g_object_unref(w->book_filter);
    w->book_view = g_object_get_data(G_OBJECT(sw), "view");
    g_signal_connect(w->book_view, "row-activated", G_CALLBACK(on_row_activated), w);
    g_signal_connect(w->book_view, "button-press-event", G_CALLBACK(on_view_press), w);
    hb = gtk_hbox_new(FALSE, 4);
    gtk_box_pack_start(GTK_BOX(hb), gtk_image_new_from_pixbuf(icon_get(ICON_CONTACT)),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), gtk_label_new(_("Contacts and Groups")), FALSE, FALSE, 0);
    gtk_widget_show_all(hb);
    gtk_notebook_append_page(GTK_NOTEBOOK(w->notebook), sw, hb);

    sw = make_view(w->known_filter, FALSE);
    g_object_unref(w->known_filter);
    w->known_view = g_object_get_data(G_OBJECT(sw), "view");
    w->plus_col = g_object_get_data(G_OBJECT(w->known_view), "plus-col");
    g_signal_connect(w->known_view, "row-activated", G_CALLBACK(on_row_activated), w);
    g_signal_connect(w->known_view, "button-press-event", G_CALLBACK(on_known_press), w);
    g_signal_connect(w->known_view, "button-press-event", G_CALLBACK(on_view_press), w);
    gtk_widget_set_tooltip_text(w->known_view,
        _("Addresses collected from the messages you received and sent. The + adds one "
          "to the address book; select several with Ctrl or Shift and use «Add to "
          "Address Book»."));
    w->known_label = gtk_label_new(NULL);
    gtk_notebook_append_page(GTK_NOTEBOOK(w->notebook), sw, w->known_label);
    gtk_box_pack_start(GTK_BOX(vb), w->notebook, TRUE, TRUE, 0);

    l = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(l), _("<small>Tip: the <b>+</b> button next to each "
                                         "address of a message adds it here.</small>"));
    gtk_misc_set_alignment(GTK_MISC(l), 0, 0.5);
    gtk_misc_set_padding(GTK_MISC(l), 6, 3);
    gtk_box_pack_start(GTK_BOX(vb), l, FALSE, FALSE, 0);

    fill_book(w);
    w->listener = addrbook_connect_changed(on_book_changed, w);
    g_signal_connect(w->notebook, "switch-page", G_CALLBACK(on_tab_switched), w);
    gtk_widget_set_sensitive(GTK_WIDGET(w->add_btn), FALSE);
    gtk_widget_show_all(w->win);
    gtk_widget_grab_focus(w->search);
}
