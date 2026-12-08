/* compose.c - ventana para escribir, responder y reenviar mensajes
 *
 * El mensaje se arma con GMime y, si se pide, se firma o cifra con GnuPG
 * (PGP/MIME). El armado y el envío por SMTP corren en un hilo aparte: así
 * la ventana no se traba mientras gpg-agent pide la frase o el servidor
 * tarda. Una copia queda en Enviados (IMAP APPEND).
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <glib/gstdio.h>
#include <gdk/gdkkeysyms.h>
#include <gmime/gmime.h>
#include "compose.h"
#include "message.h"
#include "crypto.h"
#include "smtp.h"
#include "imap.h"
#include "mailsync.h"
#include "attach.h"
#include "icons.h"
#include "i18n.h"
#ifdef HAVE_GTKSPELL
#include <gtkspell/gtkspell.h>
#endif

#define USER_AGENT  "PelicanMail/0.3.0"
#define DRAFT_HDR   "X-PelicanMail-Draft"

enum { A_ICON, A_NAME, A_SIZE, A_PATH, A_PART, A_N };

typedef struct {
    GtkWidget    *window;
    GtkWidget    *from, *to, *cc, *bcc, *subject, *text, *status, *spinner;
    GtkWidget    *sign, *encrypt, *spell_btn, *lang_btn;
    GtkWidget    *attach_box, *attach_view;
    GtkListStore *attach;
    GPtrArray    *account_ids;          /* índice del combo -> id */
    ComposeMode   mode;
    char         *src_account, *src_folder;
    guint32       src_uid;
    char         *in_reply_to, *references;
    char         *draft_id;             /* para reemplazar el borrador anterior */
    gboolean      draft_saved;          /* ya se guardó alguno en esta ventana */
    gboolean      modified, busy;
    GMimeMessage *src_msg;              /* mantiene vivos los adjuntos reenviados */
    char         *spell_lang;
} Compose;

static ComposePasswordFunc pw_func;
static gpointer            pw_data;

void
compose_set_password_func(ComposePasswordFunc f, gpointer data)
{
    pw_func = f;
    pw_data = data;
}

/* ====================================================================
 * Utilidades
 * ==================================================================== */

static Account *
find_account(const char *id)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; id && i < arr->len; i++)
        if (!g_strcmp0(((Account *) arr->pdata[i])->id, id))
            return arr->pdata[i];
    return NULL;
}

static Account *
current_account(Compose *c)
{
    int i = gtk_combo_box_get_active(GTK_COMBO_BOX(c->from));
    if (i < 0 || (guint) i >= c->account_ids->len)
        return NULL;
    return find_account(c->account_ids->pdata[i]);
}

static void
set_status(Compose *c, const char *fmt, ...)
{
    va_list ap;
    char   *s;
    va_start(ap, fmt);
    s = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    gtk_label_set_text(GTK_LABEL(c->status), s);
    g_free(s);
}

static void
error_dialog(Compose *c, const char *primary, const char *secondary)
{
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(c->window), GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", primary);
    if (secondary)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", secondary);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static char *
body_text(Compose *c)
{
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->text));
    GtkTextIter    s, e;
    gtk_text_buffer_get_bounds(b, &s, &e);
    return gtk_text_buffer_get_text(b, &s, &e, FALSE);
}

/* Agrega las direcciones de una lista (también dentro de grupos) */
static void
collect_addrs(InternetAddressList *l, GPtrArray *out)
{
    int i, n = l ? internet_address_list_length(l) : 0;
    for (i = 0; i < n; i++) {
        InternetAddress *ia = internet_address_list_get_address(l, i);
        if (INTERNET_ADDRESS_IS_MAILBOX(ia)) {
            const char *addr = internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(ia));
            if (addr && *addr)
                g_ptr_array_add(out, g_strdup(addr));
        } else if (INTERNET_ADDRESS_IS_GROUP(ia)) {
            collect_addrs(internet_address_group_get_members(INTERNET_ADDRESS_GROUP(ia)), out);
        }
    }
}

static gboolean
is_own_address(const char *addr)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; i < arr->len; i++)
        if (!g_ascii_strcasecmp(((Account *) arr->pdata[i])->email, addr))
            return TRUE;
    return FALSE;
}

/* Lista para mostrar, sin las direcciones propias ni las de 'skip' */
static char *
list_without(InternetAddressList *l, GPtrArray *skip)
{
    GString *s = g_string_new(NULL);
    int      i, n = l ? internet_address_list_length(l) : 0;
    for (i = 0; i < n; i++) {
        InternetAddress *ia = internet_address_list_get_address(l, i);
        const char      *addr;
        guint            j;
        gboolean         dup = FALSE;
        char            *str;
        if (!INTERNET_ADDRESS_IS_MAILBOX(ia))
            continue;
        addr = internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(ia));
        if (!addr || is_own_address(addr))
            continue;
        for (j = 0; skip && j < skip->len && !dup; j++)
            dup = !g_ascii_strcasecmp(skip->pdata[j], addr);
        if (dup)
            continue;
        if (skip)
            g_ptr_array_add(skip, g_strdup(addr));
        str = internet_address_to_string(ia, NULL, FALSE);
        g_string_append_printf(s, "%s%s", s->len ? ", " : "", str);
        g_free(str);
    }
    return g_string_free(s, FALSE);
}

static char *
prefixed_subject(const char *subj, const char *prefix)
{
    const char *s = subj ? subj : "";
    size_t      n = strlen(prefix);
    if (!g_ascii_strncasecmp(s, prefix, n))
        return g_strdup(s);
    return g_strconcat(prefix, " ", s, NULL);
}

static char *
quote_text(const char *body)
{
    GString *q = g_string_new(NULL);
    char   **lines = g_strsplit(body ? body : "", "\n", -1);
    int      i, n = g_strv_length(lines);
    /* sin las líneas vacías del final */
    while (n > 0 && !*g_strstrip(lines[n - 1]))
        n--;
    for (i = 0; i < n; i++)
        g_string_append_printf(q, lines[i][0] == '>' ? ">%s\n" : "> %s\n", lines[i]);
    g_strfreev(lines);
    return g_string_free(q, FALSE);
}

/* ====================================================================
 * Libreta de direcciones (para completar al escribir)
 *
 * ~/.local/share/pelicanmail/direcciones: una «Nombre <dirección>» por
 * línea. Se agregan los destinatarios al enviar y los remitentes a los
 * que se responde.
 * ==================================================================== */

static char *
addrbook_path(void)
{
    return g_build_filename(g_get_user_data_dir(), "pelicanmail", "direcciones", NULL);
}

static GtkListStore *
addrbook_store(void)
{
    static GtkListStore *store;
    char  *path, *data = NULL;

    if (store)
        return store;
    store = gtk_list_store_new(1, G_TYPE_STRING);
    path = addrbook_path();
    if (g_file_get_contents(path, &data, NULL, NULL)) {
        char **lines = g_strsplit(data, "\n", -1);
        int    i;
        for (i = 0; lines[i]; i++)
            if (*g_strstrip(lines[i]))
                gtk_list_store_insert_with_values(store, NULL, -1, 0, lines[i], -1);
        g_strfreev(lines);
        g_free(data);
    }
    g_free(path);
    return store;
}

static void
addrbook_add_list(InternetAddressList *l)
{
    GtkListStore *store = addrbook_store();
    gboolean      changed = FALSE;
    int           i, n = l ? internet_address_list_length(l) : 0;

    for (i = 0; i < n; i++) {
        InternetAddress *ia = internet_address_list_get_address(l, i);
        const char      *addr;
        GtkTreeIter      it;
        gboolean         valid, found = FALSE;
        char            *str;
        if (!INTERNET_ADDRESS_IS_MAILBOX(ia))
            continue;
        addr = internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(ia));
        if (!addr || !strchr(addr, '@') || is_own_address(addr))
            continue;
        valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(store), &it);
        while (valid && !found) {
            char *e;
            gtk_tree_model_get(GTK_TREE_MODEL(store), &it, 0, &e, -1);
            found = e && strcasestr(e, addr) != NULL;
            g_free(e);
            valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(store), &it);
        }
        if (found)
            continue;
        str = internet_address_to_string(ia, NULL, FALSE);
        gtk_list_store_insert_with_values(store, NULL, -1, 0, str, -1);
        g_free(str);
        changed = TRUE;
    }
    if (changed) {
        GString    *s = g_string_new(NULL);
        GtkTreeIter it;
        gboolean    valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(store), &it);
        char       *path = addrbook_path(), *dir = g_path_get_dirname(path);
        while (valid) {
            char *e;
            gtk_tree_model_get(GTK_TREE_MODEL(store), &it, 0, &e, -1);
            g_string_append_printf(s, "%s\n", e);
            g_free(e);
            valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(store), &it);
        }
        g_mkdir_with_parents(dir, 0700);
        g_file_set_contents(path, s->str, s->len, NULL);
        g_string_free(s, TRUE);
        g_free(path);
        g_free(dir);
    }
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
    char       *e, *fe, *ft;
    gboolean    r;

    if (strlen(tok) < 2)
        return FALSE;
    gtk_tree_model_get(gtk_entry_completion_get_model(comp), it, 0, &e, -1);
    fe = g_utf8_casefold(e ? e : "", -1);
    ft = g_utf8_casefold(tok, -1);
    r = strstr(fe, ft) != NULL;   /* coincide con nombre o dirección */
    g_free(e); g_free(fe); g_free(ft);
    return r;
}

static gboolean
completion_selected(GtkEntryCompletion *comp, GtkTreeModel *m, GtkTreeIter *it, gpointer data)
{
    GtkWidget  *entry = gtk_entry_completion_get_entry(comp);
    const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
    const char *tok = last_token(text);
    char       *e, *head, *n;

    gtk_tree_model_get(m, it, 0, &e, -1);
    head = g_strndup(text, tok - text);
    n = g_strconcat(head, e, ", ", NULL);
    gtk_entry_set_text(GTK_ENTRY(entry), n);
    gtk_editable_set_position(GTK_EDITABLE(entry), -1);
    g_free(e); g_free(head); g_free(n);
    return TRUE;
}

static void
attach_completion(GtkWidget *entry)
{
    GtkEntryCompletion *comp = gtk_entry_completion_new();
    gtk_entry_completion_set_model(comp, GTK_TREE_MODEL(addrbook_store()));
    gtk_entry_completion_set_text_column(comp, 0);
    gtk_entry_completion_set_match_func(comp, completion_match, NULL, NULL);
    gtk_entry_completion_set_minimum_key_length(comp, 2);
    g_signal_connect(comp, "match-selected", G_CALLBACK(completion_selected), NULL);
    gtk_entry_set_completion(GTK_ENTRY(entry), comp);
    g_object_unref(comp);
}

/* ====================================================================
 * Adjuntos
 * ==================================================================== */

static void
update_attach_box(Compose *c)
{
    gboolean any = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(c->attach), NULL) > 0;
    gtk_widget_set_visible(c->attach_box, any);
}

static GdkPixbuf *
type_icon(const char *ctype)
{
    GIcon       *gi = g_content_type_get_icon(ctype);
    GtkIconInfo *info = gtk_icon_theme_lookup_by_gicon(gtk_icon_theme_get_default(), gi, 24,
                                                       GTK_ICON_LOOKUP_USE_BUILTIN);
    GdkPixbuf   *pb = info ? gtk_icon_info_load_icon(info, NULL) : NULL;
    if (info)
        gtk_icon_info_free(info);
    g_object_unref(gi);
    if (!pb)
        pb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), GTK_STOCK_FILE, 24, 0, NULL);
    return pb;
}

static void
add_attachment_file(Compose *c, const char *path)
{
    GStatBuf    st;
    char       *name, *size, *ctype;
    GdkPixbuf  *pb;

    if (g_stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        set_status(c, _("Cannot attach %s: it is not a readable file"), path);
        return;
    }
    name = g_path_get_basename(path);
    size = g_format_size(st.st_size);
    ctype = g_content_type_guess(name, NULL, 0, NULL);
    pb = type_icon(ctype);
    gtk_list_store_insert_with_values(c->attach, NULL, -1, A_ICON, pb, A_NAME, name,
                                      A_SIZE, size, A_PATH, path, A_PART, NULL, -1);
    if (pb)
        g_object_unref(pb);
    g_free(name); g_free(size); g_free(ctype);
    c->modified = TRUE;
    update_attach_box(c);
}

static void
add_attachment_part(Compose *c, GMimeObject *part)
{
    static guint idx;
    char       *name, *ctype, *size;
    GdkPixbuf  *pb;

    if (!GMIME_IS_PART(part))
        return;
    name = attach_filename(GMIME_PART(part), ++idx);
    ctype = attach_content_type(GMIME_PART(part), name);
    size = g_format_size(MAX(attach_size(GMIME_PART(part)), 0));
    pb = type_icon(ctype);

    gtk_list_store_insert_with_values(c->attach, NULL, -1, A_ICON, pb, A_NAME, name,
                                      A_SIZE, size, A_PATH, NULL, A_PART, part, -1);
    if (pb)
        g_object_unref(pb);
    g_free(name);
    g_free(ctype);
    g_free(size);
    update_attach_box(c);
}

static void
on_attach(GtkWidget *w, Compose *c)
{
    GtkWidget *dlg = gtk_file_chooser_dialog_new(_("Attach Files"), GTK_WINDOW(c->window),
                                                 GTK_FILE_CHOOSER_ACTION_OPEN,
                                                 GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                                 _("_Attach"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dlg), TRUE);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        GSList *names = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(dlg)), *l;
        for (l = names; l; l = l->next)
            add_attachment_file(c, l->data);
        g_slist_free_full(names, g_free);
    }
    gtk_widget_destroy(dlg);
}

static void
remove_selected_attachment(Compose *c)
{
    GtkTreeIter   it;
    GtkTreeModel *m;
    if (gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(c->attach_view)), &m, &it)) {
        gtk_list_store_remove(c->attach, &it);
        c->modified = TRUE;
        update_attach_box(c);
    }
}

static void
on_remove_attachment(GtkWidget *w, Compose *c)
{
    remove_selected_attachment(c);
}

static gboolean
on_attach_key(GtkWidget *w, GdkEventKey *ev, Compose *c)
{
    if (ev->keyval == GDK_KEY_Delete || ev->keyval == GDK_KEY_KP_Delete) {
        remove_selected_attachment(c);
        return TRUE;
    }
    return FALSE;
}

/* Archivos arrastrados desde el administrador de archivos */
static int
attach_uris(Compose *c, GtkSelectionData *sd)
{
    char **uris = gtk_selection_data_get_uris(sd);
    int    i, n = 0;

    for (i = 0; uris && uris[i]; i++) {
        char *path = g_filename_from_uri(uris[i], NULL, NULL);
        if (path) {
            add_attachment_file(c, path);
            n++;
        }
        g_free(path);
    }
    g_strfreev(uris);
    return n;
}

/* sobre la ventana (GTK_DEST_DEFAULT_ALL termina el arrastre solo) */
static void
on_window_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y, GtkSelectionData *sd,
               guint info, guint time, Compose *c)
{
    attach_uris(c, sd);
}

/* sobre el texto: archivos se adjuntan; texto se pega como siempre */
static void
on_text_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y, GtkSelectionData *sd,
             guint info, guint time, Compose *c)
{
    if (info != 1000)
        return;
    gtk_drag_finish(ctx, attach_uris(c, sd) > 0, FALSE, time);
    g_signal_stop_emission_by_name(w, "drag-data-received");
}

/* ====================================================================
 * Corrector ortográfico
 * ==================================================================== */

#ifdef HAVE_GTKSPELL
static char *
spell_conf_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "pelicanmail", "pelicanmail.conf", NULL);
}

static void
spell_save(const char *lang, gboolean on)
{
    GKeyFile *kf = g_key_file_new();
    char     *p = spell_conf_path(), *d = g_path_get_dirname(p), *data;
    g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
    if (lang)
        g_key_file_set_string(kf, "ortografia", "idioma", lang);
    g_key_file_set_boolean(kf, "ortografia", "activa", on);
    data = g_key_file_to_data(kf, NULL, NULL);
    g_mkdir_with_parents(d, 0700);
    g_file_set_contents(p, data, -1, NULL);
    g_free(data); g_free(d); g_free(p);
    g_key_file_free(kf);
}

static void
spell_load(char **lang, gboolean *on)
{
    GKeyFile *kf = g_key_file_new();
    char     *p = spell_conf_path();
    GError   *e = NULL;
    *lang = NULL;
    *on = TRUE;
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
        *lang = g_key_file_get_string(kf, "ortografia", "idioma", NULL);
        *on = g_key_file_get_boolean(kf, "ortografia", "activa", &e);
        if (e) {
            *on = TRUE;
            g_error_free(e);
        }
    }
    g_free(p);
    g_key_file_free(kf);
}

/* Diccionarios instalados (hunspell/myspell): es_UY, en_US, pt_BR... */
static GPtrArray *
spell_languages(void)
{
    const char *dirs[] = { "/usr/share/hunspell", "/usr/share/myspell",
                           "/usr/share/myspell/dicts", "/usr/local/share/hunspell", NULL };
    GPtrArray  *out = g_ptr_array_new_with_free_func(g_free);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    int         i;

    for (i = 0; dirs[i]; i++) {
        GDir       *d = g_dir_open(dirs[i], 0, NULL);
        const char *e;
        while (d && (e = g_dir_read_name(d))) {
            char *code;
            if (!g_str_has_suffix(e, ".dic") || strchr(e, '-'))
                continue;
            code = g_strndup(e, strlen(e) - 4);
            if (g_hash_table_contains(seen, code) || strlen(code) < 2) {
                g_free(code);
                continue;
            }
            g_hash_table_add(seen, code);
            g_ptr_array_add(out, code);
        }
        if (d)
            g_dir_close(d);
    }
    g_hash_table_destroy(seen);
    g_ptr_array_sort(out, (GCompareFunc) g_ascii_strcasecmp);
    return out;
}

/* «es_UY» -> «Español (Uruguay)» */
static char *
lang_name(const char *code)
{
    static const struct { const char *c; const char *n; } langs[] = {
        { "es", N_("Spanish") }, { "en", N_("English") }, { "pt", N_("Portuguese") },
        { "fr", N_("French") }, { "de", N_("German") }, { "it", N_("Italian") },
        { "ca", N_("Catalan") }, { "gl", N_("Galician") }, { "eu", N_("Basque") },
        { "nl", N_("Dutch") }, { "eo", N_("Esperanto") }, { "la", N_("Latin") },
    };
    static const struct { const char *c; const char *n; } regions[] = {
        { "UY", N_("Uruguay") }, { "AR", N_("Argentina") }, { "ES", N_("Spain") },
        { "MX", N_("Mexico") }, { "CL", N_("Chile") }, { "US", N_("United States") },
        { "GB", N_("United Kingdom") }, { "BR", N_("Brazil") }, { "PT", N_("Portugal") },
        { "FR", N_("France") }, { "DE", N_("Germany") }, { "IT", N_("Italy") },
        { "PY", N_("Paraguay") }, { "CA", N_("Canada") }, { "AU", N_("Australia") },
    };
    const char *ln = NULL, *rn = NULL;
    char        l[4] = "", *us = strchr(code, '_');
    guint       i;

    g_strlcpy(l, code, us && us - code < 4 ? (gsize) (us - code + 1) : sizeof l);
    for (i = 0; i < G_N_ELEMENTS(langs); i++)
        if (!strcmp(langs[i].c, l))
            ln = _(langs[i].n);
    for (i = 0; us && i < G_N_ELEMENTS(regions); i++)
        if (!strcmp(regions[i].c, us + 1))
            rn = _(regions[i].n);
    if (!ln)
        return g_strdup(code);
    if (us)
        return g_strdup_printf("%s (%s)", ln, rn ? rn : us + 1);
    return g_strdup(ln);
}

static void
spell_apply(Compose *c)
{
    gboolean  on = gtk_toggle_tool_button_get_active(GTK_TOGGLE_TOOL_BUTTON(c->spell_btn));
    GtkSpell *sp = gtkspell_get_from_text_view(GTK_TEXT_VIEW(c->text));
    GError   *e = NULL;

    if (!on) {
        if (sp)
            gtkspell_detach(sp);
        return;
    }
    if (sp) {
        if (!gtkspell_set_language(sp, c->spell_lang, &e)) {
            set_status(c, _("Spell checking: %s"), e->message);
            g_error_free(e);
        }
    } else if (!gtkspell_new_attach(GTK_TEXT_VIEW(c->text), c->spell_lang, &e)) {
        set_status(c, _("Spell checking: %s"), e->message);
        g_error_free(e);
        gtk_toggle_tool_button_set_active(GTK_TOGGLE_TOOL_BUTTON(c->spell_btn), FALSE);
    }
}

static void
on_spell_toggled(GtkToggleToolButton *b, Compose *c)
{
    spell_apply(c);
    spell_save(c->spell_lang, gtk_toggle_tool_button_get_active(b));
}

static void
on_lang_chosen(GtkCheckMenuItem *item, Compose *c)
{
    const char *code = g_object_get_data(G_OBJECT(item), "code");
    char       *nice;
    if (!gtk_check_menu_item_get_active(item))
        return;
    g_free(c->spell_lang);
    c->spell_lang = g_strdup(code);
    nice = lang_name(code);
    gtk_tool_button_set_label(GTK_TOOL_BUTTON(c->lang_btn), nice);
    g_free(nice);
    gtk_toggle_tool_button_set_active(GTK_TOGGLE_TOOL_BUTTON(c->spell_btn), TRUE);
    spell_apply(c);
    spell_save(c->spell_lang, TRUE);
}

static void
on_lang_menu(GtkWidget *w, Compose *c)
{
    GtkWidget *menu = gtk_menu_new();
    GPtrArray *langs = spell_languages();
    GSList    *grp = NULL;
    guint      i;

    if (!langs->len) {
        GtkWidget *it = gtk_menu_item_new_with_label(
            _("No dictionaries installed (hunspell-es, hunspell-en…)"));
        gtk_widget_set_sensitive(it, FALSE);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    }
    for (i = 0; i < langs->len; i++) {
        const char *code = langs->pdata[i];
        char       *nice = lang_name(code);
        GtkWidget  *it = gtk_radio_menu_item_new_with_label(grp, nice);
        grp = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(it));
        g_object_set_data_full(G_OBJECT(it), "code", g_strdup(code), g_free);
        if (!g_strcmp0(code, c->spell_lang))
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(it), TRUE);
        g_signal_connect(it, "toggled", G_CALLBACK(on_lang_chosen), c);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
        g_free(nice);
    }
    g_ptr_array_free(langs, TRUE);
    gtk_widget_show_all(menu);
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, NULL, NULL, 0, gtk_get_current_event_time());
}

/* Idioma inicial: el guardado, o el del sistema si hay diccionario */
static char *
default_lang(void)
{
    GPtrArray          *langs = spell_languages();
    const char * const *names = g_get_language_names();
    const char         *env[] = { g_getenv("LC_ALL"), g_getenv("LC_MESSAGES"),
                                  g_getenv("LANG") };
    GPtrArray          *sysv = g_ptr_array_new();
    const char        **sys;
    char               *r = NULL;
    int                 i;
    guint               j;

    /* primero la configuración regional (es_UY), después LANGUAGE */
    for (j = 0; j < G_N_ELEMENTS(env); j++)
        if (env[j] && *env[j] && strcmp(env[j], "C") && strcmp(env[j], "POSIX"))
            g_ptr_array_add(sysv, (gpointer) env[j]);
    for (i = 0; names[i]; i++)
        g_ptr_array_add(sysv, (gpointer) names[i]);
    g_ptr_array_add(sysv, NULL);
    sys = (const char **) sysv->pdata;

    for (i = 0; sys[i] && !r; i++)
        for (j = 0; j < langs->len && !r; j++) {
            char *code = langs->pdata[j];
            if (!g_ascii_strncasecmp(sys[i], code, strlen(code)) &&
                (sys[i][strlen(code)] == 0 || sys[i][strlen(code)] == '.'))
                r = g_strdup(code);
        }
    for (j = 0; j < langs->len && !r; j++)   /* mismo idioma, otra región */
        for (i = 0; sys[i] && !r; i++)
            if (strlen(sys[i]) >= 2 && !g_ascii_strncasecmp(sys[i], langs->pdata[j], 2))
                r = g_strdup(langs->pdata[j]);
    if (!r && langs->len)
        r = g_strdup(langs->pdata[0]);
    g_ptr_array_free(langs, TRUE);
    g_ptr_array_free(sysv, TRUE);
    return r;
}
#endif

/* ====================================================================
 * Armado del mensaje
 * ==================================================================== */

typedef struct {
    /* datos tomados de la ventana (hilo principal) */
    Account   *acc;               /* copia */
    char      *password;
    char      *to, *cc, *bcc, *subject, *body;
    char      *in_reply_to, *references, *draft_id;
    GPtrArray *files;             /* rutas */
    GPtrArray *parts;             /* GMimeObject* (con ref) */
    gboolean   sign, encrypt, draft;
    /* resultado */
    GBytes    *sent;              /* lo que se mandó (sin Cco) */
    GBytes    *copy;              /* copia para Enviados/Borradores (con Cco) */
    GError    *error;
    char      *cert_fpr, *cert_info;
    AccountSecurity used_sec;
} Job;

static void
job_free(Job *j)
{
    account_free(j->acc);
    if (j->password) {
        memset(j->password, 0, strlen(j->password));
        g_free(j->password);
    }
    g_free(j->to); g_free(j->cc); g_free(j->bcc); g_free(j->subject); g_free(j->body);
    g_free(j->in_reply_to); g_free(j->references); g_free(j->draft_id);
    g_ptr_array_free(j->files, TRUE);
    g_ptr_array_free(j->parts, TRUE);
    if (j->sent) g_bytes_unref(j->sent);
    if (j->copy) g_bytes_unref(j->copy);
    g_clear_error(&j->error);
    g_free(j->cert_fpr);
    g_free(j->cert_info);
    g_free(j);
}

static GMimeObject *
file_part(const char *path, GError **err)
{
    char         *name = g_path_get_basename(path);
    char         *ctype = g_content_type_guess(name, NULL, 0, NULL);
    char         *mime = g_content_type_get_mime_type(ctype);
    char        **tp = g_strsplit(mime ? mime : "application/octet-stream", "/", 2);
    GMimePart    *part = g_mime_part_new_with_type(tp[0], tp[1] ? tp[1] : "octet-stream");
    GMimeStream  *st = g_mime_stream_fs_open(path, O_RDONLY, 0, err);
    GMimeDataWrapper *dw;

    g_strfreev(tp);
    g_free(mime);
    g_free(ctype);
    if (!st) {
        g_object_unref(part);
        g_free(name);
        return NULL;
    }
    dw = g_mime_data_wrapper_new_with_stream(st, GMIME_CONTENT_ENCODING_DEFAULT);
    g_mime_part_set_content(part, dw);
    g_object_unref(dw);
    g_object_unref(st);
    g_mime_part_set_filename(part, name);
    g_mime_object_set_disposition(GMIME_OBJECT(part), GMIME_DISPOSITION_ATTACHMENT);
    g_mime_part_set_content_encoding(part, GMIME_CONTENT_ENCODING_BASE64);
    g_free(name);
    return GMIME_OBJECT(part);
}

static GBytes *
serialize(GMimeObject *obj, gboolean hide_bcc)
{
    GMimeFormatOptions *fo = g_mime_format_options_new();
    GMimeStream        *mem = g_mime_stream_mem_new();
    GByteArray         *ba;
    GBytes             *b;

    g_mime_format_options_set_newline_format(fo, GMIME_NEWLINE_FORMAT_DOS);
    if (hide_bcc)
        g_mime_format_options_add_hidden_header(fo, "Bcc");
    g_mime_object_write_to_stream(obj, fo, mem);
    ba = g_mime_stream_mem_get_byte_array(GMIME_STREAM_MEM(mem));
    b = g_bytes_new(ba->data, ba->len);
    g_object_unref(mem);
    g_mime_format_options_free(fo);
    return b;
}

static void
add_list(GMimeMessage *m, GMimeAddressType t, const char *text)
{
    InternetAddressList *l;
    if (!text || !*g_strstrip((char *) text))
        return;
    l = internet_address_list_parse(NULL, text);
    if (l) {
        internet_address_list_append(g_mime_message_get_addresses(m, t), l);
        g_object_unref(l);
    }
}

/* Arma el mensaje (y lo firma o cifra). Corre en el hilo de envío. */
static GMimeMessage *
build_message(Job *j, GPtrArray *rcpts, GError **err)
{
    GMimeMessage  *m = g_mime_message_new(TRUE);
    GMimeTextPart *tp;
    GMimeObject   *entity;
    GDateTime     *now = g_date_time_new_now_local();
    const char    *at = strchr(j->acc->email, '@');
    char          *mid = g_mime_utils_generate_message_id(at ? at + 1 : "pelicanmail.local");
    guint          i;

    g_mime_message_add_mailbox(m, GMIME_ADDRESS_TYPE_FROM, j->acc->fullname, j->acc->email);
    add_list(m, GMIME_ADDRESS_TYPE_TO, j->to);
    add_list(m, GMIME_ADDRESS_TYPE_CC, j->cc);
    add_list(m, GMIME_ADDRESS_TYPE_BCC, j->bcc);
    g_mime_message_set_subject(m, j->subject, "utf-8");
    g_mime_message_set_date(m, now);
    g_mime_message_set_message_id(m, mid);
    if (j->in_reply_to)
        g_mime_object_set_header(GMIME_OBJECT(m), "In-Reply-To", j->in_reply_to, NULL);
    if (j->references)
        g_mime_object_set_header(GMIME_OBJECT(m), "References", j->references, NULL);
    g_mime_object_set_header(GMIME_OBJECT(m), "User-Agent", USER_AGENT, NULL);
    if (j->draft && j->draft_id)
        g_mime_object_set_header(GMIME_OBJECT(m), DRAFT_HDR, j->draft_id, NULL);
    g_date_time_unref(now);
    g_free(mid);

    tp = g_mime_text_part_new_with_subtype("plain");
    g_mime_text_part_set_text(tp, j->body);
    g_mime_part_set_content_encoding(GMIME_PART(tp),
        g_mime_part_get_best_content_encoding(GMIME_PART(tp), GMIME_ENCODING_CONSTRAINT_7BIT));
    entity = GMIME_OBJECT(tp);

    if (j->files->len || j->parts->len) {
        GMimeMultipart *mp = g_mime_multipart_new_with_subtype("mixed");
        g_mime_multipart_add(mp, entity);
        g_object_unref(entity);
        for (i = 0; i < j->parts->len; i++)
            g_mime_multipart_add(mp, j->parts->pdata[i]);
        for (i = 0; i < j->files->len; i++) {
            GMimeObject *fp = file_part(j->files->pdata[i], err);
            if (!fp) {
                g_object_unref(mp);
                g_object_unref(m);
                return NULL;
            }
            g_mime_multipart_add(mp, fp);
            g_object_unref(fp);
        }
        entity = GMIME_OBJECT(mp);
    }

    if (!j->draft && (j->sign || j->encrypt)) {
        GMimeCryptoContext *ctx = g_mime_gpg_context_new();
        GMimeObject        *done = NULL;

        /* lo firmado no debe cambiar en el camino: todo en 7 bits */
        g_mime_object_encode(entity, GMIME_ENCODING_CONSTRAINT_7BIT);
        if (j->encrypt) {
            GPtrArray *keys = g_ptr_array_new();
            for (i = 0; i < rcpts->len; i++)
                g_ptr_array_add(keys, rcpts->pdata[i]);
            g_ptr_array_add(keys, j->acc->email);   /* para poder leer la copia en Enviados */
            done = GMIME_OBJECT(g_mime_multipart_encrypted_encrypt(
                       ctx, entity, j->sign, j->acc->email, GMIME_ENCRYPT_ALWAYS_TRUST,
                       keys, err));
            g_ptr_array_free(keys, TRUE);
        } else {
            done = GMIME_OBJECT(g_mime_multipart_signed_sign(ctx, entity, j->acc->email, err));
        }
        g_object_unref(ctx);
        g_object_unref(entity);
        if (!done) {
            g_object_unref(m);
            return NULL;
        }
        entity = done;
    }
    g_mime_message_set_mime_part(m, entity);
    g_object_unref(entity);
    return m;
}

static GPtrArray *
job_recipients(Job *j)
{
    GPtrArray          *out = g_ptr_array_new_with_free_func(g_free);
    const char         *lists[] = { j->to, j->cc, j->bcc };
    guint               i;
    for (i = 0; i < G_N_ELEMENTS(lists); i++) {
        InternetAddressList *l = lists[i] && *lists[i] ? internet_address_list_parse(NULL, lists[i])
                                                       : NULL;
        if (l) {
            collect_addrs(l, out);
            g_object_unref(l);
        }
    }
    return out;
}

static void
send_thread(GTask *task, gpointer src, gpointer data, GCancellable *cancel)
{
    Job          *j = data;
    GPtrArray    *rcpts = job_recipients(j);
    GMimeMessage *m = build_message(j, rcpts, &j->error);

    if (m) {
        j->sent = serialize(GMIME_OBJECT(m), TRUE);
        j->copy = serialize(GMIME_OBJECT(m), FALSE);
        if (!j->draft) {
            SmtpServer srv = {
                j->acc->smtp_server, j->acc->smtp_port, j->acc->smtp_security,
                j->acc->smtp_tls_fpr,
                j->acc->smtp_auth ? (j->acc->smtp_same_login ? j->acc->in_user
                                                             : j->acc->smtp_user) : NULL,
                j->password
            };
            j->used_sec = srv.sec;
            smtp_send(&srv, j->acc->email, rcpts, j->sent, cancel, &j->cert_fpr,
                      &j->cert_info, &j->used_sec, &j->error);
        }
        g_object_unref(m);
    }
    g_ptr_array_free(rcpts, TRUE);
    g_task_return_boolean(task, TRUE);
}

/* ====================================================================
 * Enviar y guardar borrador
 * ==================================================================== */

static void set_busy(Compose *c, gboolean busy);
static void start_send(Compose *c, gboolean draft, const char *why);

static Job *
job_from_window(Compose *c, gboolean draft)
{
    Job          *j = g_new0(Job, 1);
    Account      *a = current_account(c);
    GtkTreeIter   it;
    gboolean      valid;

    j->acc = account_copy(a);
    j->to = g_strdup(gtk_entry_get_text(GTK_ENTRY(c->to)));
    j->cc = g_strdup(gtk_entry_get_text(GTK_ENTRY(c->cc)));
    j->bcc = g_strdup(gtk_entry_get_text(GTK_ENTRY(c->bcc)));
    j->subject = g_strdup(gtk_entry_get_text(GTK_ENTRY(c->subject)));
    j->body = body_text(c);
    j->in_reply_to = g_strdup(c->in_reply_to);
    j->references = g_strdup(c->references);
    j->draft_id = g_strdup(c->draft_id);
    j->draft = draft;
    j->sign = gtk_toggle_tool_button_get_active(GTK_TOGGLE_TOOL_BUTTON(c->sign));
    j->encrypt = gtk_toggle_tool_button_get_active(GTK_TOGGLE_TOOL_BUTTON(c->encrypt));
    j->files = g_ptr_array_new_with_free_func(g_free);
    j->parts = g_ptr_array_new_with_free_func(g_object_unref);
    valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(c->attach), &it);
    while (valid) {
        char        *path;
        GMimeObject *part;
        gtk_tree_model_get(GTK_TREE_MODEL(c->attach), &it, A_PATH, &path, A_PART, &part, -1);
        if (path)
            g_ptr_array_add(j->files, path);
        else if (part)
            g_ptr_array_add(j->parts, part);   /* gtk_tree_model_get dio una ref */
        valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(c->attach), &it);
    }
    return j;
}

/* Guarda una copia en la carpeta del servidor (Enviados/Borradores) o, si
 * la cuenta no es IMAP o no está conectada, en ~/.local/share/pelicanmail */
static void
store_copy(Compose *c, Account *a, const char *special, const char *flags, GBytes *data)
{
    char *folder = (a && a->in_proto == PROTO_IMAP && mailsync_running(a->id))
                   ? mailsync_special_folder(a->id, special) : NULL;
    if (folder) {
        mailsync_append(a->id, folder, flags, data);
    } else {
        const char *sub = !strcmp(special, "\\Sent") ? "Enviados" : "Borradores";
        char       *dir = g_build_filename(g_get_user_data_dir(), "pelicanmail", "local", sub,
                                           "cur", NULL);
        char       *name = g_strdup_printf("%" G_GINT64_FORMAT ".%s.pelicanmail:2,S%s",
                                           g_get_real_time(), c->draft_id,
                                           !strcmp(special, "\\Drafts") ? "D" : "");
        char       *path = g_build_filename(dir, name, NULL);
        gsize       len;
        const char *buf = g_bytes_get_data(data, &len);
        g_mkdir_with_parents(dir, 0700);
        g_file_set_contents(path, buf, len, NULL);
        g_free(path); g_free(name); g_free(dir);
    }
    g_free(folder);
}

/* Borra la versión anterior del borrador (la abierta, o la guardada antes) */
static void
drop_old_draft(Compose *c, Account *a)
{
    if (c->mode == COMPOSE_DRAFT && c->src_account && c->src_folder && c->src_uid) {
        char u[16];
        g_snprintf(u, sizeof u, "%u", c->src_uid);
        mailsync_move(c->src_account, c->src_folder, u, NULL);
        c->src_uid = 0;
    }
    if (c->draft_saved && a && a->in_proto == PROTO_IMAP && mailsync_running(a->id)) {
        char *drafts = mailsync_special_folder(a->id, "\\Drafts");
        if (drafts)
            mailsync_delete_by_header(a->id, drafts, DRAFT_HDR, c->draft_id);
        g_free(drafts);
    }
}

static gboolean
cert_dialog(Compose *c, Account *a, const char *fpr, const char *info)
{
    GtkWidget *d;
    char      *up = g_ascii_strup(fpr, -1);
    GString   *pretty = g_string_new(NULL);
    gint       r;
    guint      i;

    for (i = 0; up[i]; i += 2) {
        if (i) g_string_append_c(pretty, i % 32 ? ':' : '\n');
        g_string_append_len(pretty, up + i, 2);
    }
    d = gtk_message_dialog_new(GTK_WINDOW(c->window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING,
                               GTK_BUTTONS_NONE, _("The certificate of %s is not trusted"),
                               a->smtp_server);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        _("%s\nSHA-256 fingerprint:\n%s\n\nIf someone intercepted the "
          "connection, they could read your password and your mail. Only "
          "trust it if you know the server uses this certificate (for "
          "example, a self-signed one from your provider or your "
          "institution) and you compared the fingerprint."), info ? info : "", pretty->str);
    gtk_dialog_add_buttons(GTK_DIALOG(d), GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                           _("_Trust this certificate"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    g_string_free(pretty, TRUE);
    g_free(up);
    if (r == GTK_RESPONSE_ACCEPT) {
        g_free(a->smtp_tls_fpr);
        a->smtp_tls_fpr = g_strdup(fpr);
        accounts_save(NULL);
        return TRUE;
    }
    return FALSE;
}

static void
send_done(GObject *src, GAsyncResult *res, gpointer data)
{
    Compose *c = data;
    Job     *j = g_task_get_task_data(G_TASK(res));
    Account *a = find_account(j->acc->id);

    set_busy(c, FALSE);
    if (j->error) {
        if (g_error_matches(j->error, IMAP_ERROR, IMAP_ERROR_CERT) && a && j->cert_fpr) {
            if (cert_dialog(c, a, j->cert_fpr, j->cert_info))
                start_send(c, FALSE, NULL);
            else
                set_status(c, _("Not sent: untrusted certificate"));
        } else if (g_error_matches(j->error, SMTP_ERROR, SMTP_ERROR_AUTH) && a) {
            set_status(c, _("The server rejected the password"));
            start_send(c, FALSE, j->error->message);
        } else {
            set_status(c, j->draft ? _("The draft could not be saved")
                                   : _("The message could not be sent"));
            error_dialog(c, j->draft ? _("The draft could not be saved")
                                     : _("The message could not be sent"),
                         j->error->message);
        }
        return;
    }
    if (a && j->used_sec != a->smtp_security && !j->draft) {
        a->smtp_security = j->used_sec;   /* el puerto usaba la otra variante */
        accounts_save(NULL);
    }

    drop_old_draft(c, a);
    if (j->draft) {
        store_copy(c, a, "\\Drafts", "\\Draft \\Seen", j->copy);
        c->draft_saved = TRUE;
        c->modified = FALSE;
        set_status(c, _("Draft saved"));
        return;
    }

    store_copy(c, a, "\\Sent", "\\Seen", j->copy);
    if ((c->mode == COMPOSE_REPLY || c->mode == COMPOSE_REPLY_ALL) && c->src_account &&
        c->src_folder && c->src_uid) {
        char u[16];
        g_snprintf(u, sizeof u, "%u", c->src_uid);
        mailsync_set_flag(c->src_account, c->src_folder, u, 'R', TRUE);
    }
    {
        /* destinatarios a la libreta, para completar la próxima vez */
        const char *lists[] = { j->to, j->cc, j->bcc };
        guint       i;
        for (i = 0; i < G_N_ELEMENTS(lists); i++) {
            InternetAddressList *l = *lists[i] ? internet_address_list_parse(NULL, lists[i])
                                               : NULL;
            if (l) {
                addrbook_add_list(l);
                g_object_unref(l);
            }
        }
    }
    c->modified = FALSE;
    gtk_widget_destroy(c->window);
}

static void
set_busy(Compose *c, gboolean busy)
{
    c->busy = busy;
    gtk_widget_set_sensitive(gtk_bin_get_child(GTK_BIN(c->window)), !busy);
    gtk_widget_set_visible(c->spinner, busy);
    if (busy)
        gtk_spinner_start(GTK_SPINNER(c->spinner));
    else
        gtk_spinner_stop(GTK_SPINNER(c->spinner));
}

/* Revisa los datos antes de enviar; FALSE si hay que corregir algo */
static gboolean
validate(Compose *c)
{
    GPtrArray *all = g_ptr_array_new_with_free_func(g_free);
    GtkWidget *fields[] = { c->to, c->cc, c->bcc };
    guint      i;
    gboolean   ok = TRUE;

    if (!current_account(c)) {
        error_dialog(c, _("There is no account to send from"),
                     _("Set up an account first (Edit → New Account)."));
        g_ptr_array_free(all, TRUE);
        return FALSE;
    }
    for (i = 0; i < G_N_ELEMENTS(fields) && ok; i++) {
        const char *t = gtk_entry_get_text(GTK_ENTRY(fields[i]));
        InternetAddressList *l = *t ? internet_address_list_parse(NULL, t) : NULL;
        guint before = all->len, k;
        if (l) {
            collect_addrs(l, all);
            g_object_unref(l);
        }
        for (k = before; k < all->len && ok; k++)
            if (!strchr(all->pdata[k], '@')) {
                char *m = g_strdup_printf(_("«%s» is not a valid email address."),
                                          (char *) all->pdata[k]);
                error_dialog(c, _("Check the recipients"), m);
                g_free(m);
                gtk_widget_grab_focus(fields[i]);
                ok = FALSE;
            }
    }
    if (ok && !all->len) {
        error_dialog(c, _("The message has no recipients"),
                     _("Write at least one address in To, Cc or Bcc."));
        gtk_widget_grab_focus(c->to);
        ok = FALSE;
    }
    if (ok && !*gtk_entry_get_text(GTK_ENTRY(c->subject))) {
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(c->window), GTK_DIALOG_MODAL,
                                              GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
                                              _("Send the message without a subject?"));
        gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Add a Subject"), GTK_RESPONSE_CANCEL,
                               _("_Send Anyway"), GTK_RESPONSE_ACCEPT, NULL);
        ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
        gtk_widget_destroy(d);
        if (!ok)
            gtk_widget_grab_focus(c->subject);
    }
    g_ptr_array_free(all, TRUE);
    return ok;
}

static void
start_send(Compose *c, gboolean draft, const char *why)
{
    Job     *j;
    GTask   *task;
    Account *a = current_account(c);

    if (!draft && !why && !validate(c))
        return;
    if (!a)
        return;
    j = job_from_window(c, draft);
    if (!draft && a->smtp_auth) {
        j->password = pw_func ? pw_func(a, TRUE, why, pw_data) : NULL;
        if (!j->password) {
            set_status(c, _("Not sent: no password"));
            job_free(j);
            return;
        }
    }
    set_busy(c, TRUE);
    set_status(c, draft ? _("Saving draft…")
                        : j->encrypt ? _("Encrypting and sending…")
                        : j->sign ? _("Signing and sending…") : _("Sending…"));
    task = g_task_new(NULL, NULL, send_done, c);
    g_task_set_task_data(task, j, (GDestroyNotify) job_free);
    g_task_run_in_thread(task, send_thread);
    g_object_unref(task);
}

static void on_send(GtkWidget *w, Compose *c)       { start_send(c, FALSE, NULL); }
static void on_save_draft(GtkWidget *w, Compose *c) { start_send(c, TRUE, NULL); }

/* ====================================================================
 * Ventana
 * ==================================================================== */

static gboolean
on_delete_event(GtkWidget *w, GdkEvent *ev, Compose *c)
{
    GtkWidget *d;
    gint       r;

    if (c->busy)
        return TRUE;   /* no cerrar en medio del envío */
    if (!c->modified)
        return FALSE;
    d = gtk_message_dialog_new(GTK_WINDOW(c->window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                               GTK_BUTTONS_NONE, _("Save the message as a draft?"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        _("If you close without saving, the changes are lost."));
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("Close _Without Saving"), GTK_RESPONSE_REJECT,
                           GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                           _("_Save Draft"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    if (r == GTK_RESPONSE_REJECT)
        return FALSE;
    if (r == GTK_RESPONSE_ACCEPT)
        start_send(c, TRUE, NULL);   /* queda abierta; se cierra a mano después */
    return TRUE;
}

static void
on_destroy(GtkWidget *w, Compose *c)
{
    g_ptr_array_free(c->account_ids, TRUE);
    g_object_unref(c->attach);
    g_free(c->src_account); g_free(c->src_folder);
    g_free(c->in_reply_to); g_free(c->references); g_free(c->draft_id);
    g_free(c->spell_lang);
    if (c->src_msg)
        g_object_unref(c->src_msg);
    g_free(c);
}

static void
on_changed(GtkWidget *w, Compose *c)
{
    c->modified = TRUE;
}

static void
on_close(GtkWidget *w, Compose *c)
{
    if (!on_delete_event(c->window, NULL, c))
        gtk_widget_destroy(c->window);
}

static void
on_toggle_bcc(GtkToggleButton *b, Compose *c)
{
    GtkWidget *label = g_object_get_data(G_OBJECT(c->bcc), "label");
    gboolean   on = gtk_toggle_button_get_active(b);
    gtk_widget_set_visible(c->bcc, on);
    gtk_widget_set_visible(label, on);
    if (on)
        gtk_widget_grab_focus(c->bcc);
}

static GtkToolItem *
tool(GtkWidget *tb, const char *icon, const char *stock, const char *label, const char *tip,
     GCallback cb, Compose *c, gboolean toggle)
{
    GtkToolItem *it;
    gboolean     themed = icon && gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), icon);

    if (toggle) {
        it = themed ? gtk_toggle_tool_button_new() : gtk_toggle_tool_button_new_from_stock(stock);
        if (themed)
            gtk_tool_button_set_icon_name(GTK_TOOL_BUTTON(it), icon);
        gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), label);
    } else if (themed) {
        it = gtk_tool_button_new(NULL, label);
        gtk_tool_button_set_icon_name(GTK_TOOL_BUTTON(it), icon);
    } else {
        it = gtk_tool_button_new_from_stock(stock);
        gtk_tool_button_set_label(GTK_TOOL_BUTTON(it), label);
    }
    if (tip)
        gtk_widget_set_tooltip_text(GTK_WIDGET(it), tip);
    if (cb)
        g_signal_connect(it, toggle ? "toggled" : "clicked", cb, c);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), it, -1);
    return it;
}

static GtkWidget *
field(GtkWidget *table, int row, const char *label, GtkWidget *w)
{
    GtkWidget *l = gtk_label_new_with_mnemonic(label);
    gtk_misc_set_alignment(GTK_MISC(l), 1, 0.5);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), w);
    gtk_table_attach(GTK_TABLE(table), l, 0, 1, row, row + 1, GTK_FILL, GTK_FILL, 0, 0);
    gtk_table_attach(GTK_TABLE(table), w, 1, 2, row, row + 1, GTK_EXPAND | GTK_FILL,
                     GTK_FILL, 0, 0);
    return l;
}

static void
build_window(Compose *c, GtkWindow *parent)
{
    GtkWidget    *vbox, *tb, *table, *hpaned, *sw, *hb, *b, *lbcc, *vb2;
    GtkAccelGroup *accel = gtk_accel_group_new();
    GPtrArray    *arr = accounts_get();
    GtkTreeViewColumn *col;
    GtkCellRenderer   *r;
    GtkToolItem  *send;
    guint         i;
    GtkTargetList *tl;

    c->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(c->window), _("Write a Message"));
    gtk_window_set_default_size(GTK_WINDOW(c->window), 760, 580);
    gtk_window_set_icon_name(GTK_WINDOW(c->window), "pelicanmail");
    gtk_window_add_accel_group(GTK_WINDOW(c->window), accel);
    if (parent)
        gtk_window_set_transient_for(GTK_WINDOW(c->window), NULL);   /* ventana propia */
    g_signal_connect(c->window, "delete-event", G_CALLBACK(on_delete_event), c);
    g_signal_connect(c->window, "destroy", G_CALLBACK(on_destroy), c);

    vbox = gtk_vbox_new(FALSE, 0);
    gtk_container_add(GTK_CONTAINER(c->window), vbox);

    tb = gtk_toolbar_new();
    gtk_toolbar_set_style(GTK_TOOLBAR(tb), GTK_TOOLBAR_BOTH);
    send = tool(tb, "mail-send", GTK_STOCK_OK, _("Send"), _("Send now (Ctrl+Enter)"),
                G_CALLBACK(on_send), c, FALSE);
    gtk_widget_add_accelerator(GTK_WIDGET(send), "clicked", accel, GDK_KEY_Return,
                               GDK_CONTROL_MASK, 0);
    {
        GtkToolItem *sv = tool(tb, "document-save", GTK_STOCK_SAVE, _("Save Draft"),
                               _("Save in Drafts to finish later (Ctrl+S)"),
                               G_CALLBACK(on_save_draft), c, FALSE);
        gtk_widget_add_accelerator(GTK_WIDGET(sv), "clicked", accel, GDK_KEY_s,
                                   GDK_CONTROL_MASK, 0);
    }
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    tool(tb, "mail-attachment", GTK_STOCK_ADD, _("Attach"),
         _("Attach files (you can also drag them onto the window)"),
         G_CALLBACK(on_attach), c, FALSE);
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    c->sign = GTK_WIDGET(tool(tb, NULL, GTK_STOCK_EDIT, _("Sign"),
                              _("Sign with your GnuPG key (PGP/MIME)"), NULL, c, TRUE));
    c->encrypt = GTK_WIDGET(tool(tb, NULL, GTK_STOCK_DIALOG_AUTHENTICATION, _("Encrypt"),
                                 _("Encrypt with the recipients' GnuPG keys (PGP/MIME). "
                                   "A copy is also encrypted to you."), NULL, c, TRUE));
    gtk_tool_button_set_icon_widget(GTK_TOOL_BUTTON(c->sign),
                                    gtk_image_new_from_pixbuf(icon_get(ICON_SEAL)));
    gtk_tool_button_set_icon_widget(GTK_TOOL_BUTTON(c->encrypt),
                                    gtk_image_new_from_pixbuf(icon_get(ICON_LOCK)));
#ifdef HAVE_GTKSPELL
    gtk_toolbar_insert(GTK_TOOLBAR(tb), gtk_separator_tool_item_new(), -1);
    c->spell_btn = GTK_WIDGET(tool(tb, "tools-check-spelling", GTK_STOCK_SPELL_CHECK,
                                   _("Spelling"), _("Underline spelling mistakes"),
                                   NULL, c, TRUE));
    c->lang_btn = GTK_WIDGET(tool(tb, "preferences-desktop-locale", GTK_STOCK_INDEX,
                                  _("Language"), _("Dictionary language"),
                                  G_CALLBACK(on_lang_menu), c, FALSE));
#endif
    {
        GtkToolItem *sp = gtk_separator_tool_item_new();
        gtk_separator_tool_item_set_draw(GTK_SEPARATOR_TOOL_ITEM(sp), FALSE);
        gtk_tool_item_set_expand(sp, TRUE);
        gtk_toolbar_insert(GTK_TOOLBAR(tb), sp, -1);
    }
    tool(tb, NULL, GTK_STOCK_CLOSE, _("Close"), NULL, G_CALLBACK(on_close), c, FALSE);
    gtk_box_pack_start(GTK_BOX(vbox), tb, FALSE, FALSE, 0);

    /* encabezados */
    table = gtk_table_new(5, 2, FALSE);
    gtk_table_set_row_spacings(GTK_TABLE(table), 3);
    gtk_table_set_col_spacings(GTK_TABLE(table), 6);
    gtk_container_set_border_width(GTK_CONTAINER(table), 6);
    c->from = gtk_combo_box_new_text();
    c->account_ids = g_ptr_array_new_with_free_func(g_free);
    for (i = 0; i < arr->len; i++) {
        Account *a = arr->pdata[i];
        char    *t = a->fullname && *a->fullname
                     ? g_strdup_printf("%s <%s>  (%s)", a->fullname, a->email, a->name)
                     : g_strdup_printf("%s  (%s)", a->email, a->name);
        gtk_combo_box_append_text(GTK_COMBO_BOX(c->from), t);
        g_ptr_array_add(c->account_ids, g_strdup(a->id));
        g_free(t);
    }
    field(table, 0, _("_From:"), c->from);
    c->to = gtk_entry_new();
    c->cc = gtk_entry_new();
    c->bcc = gtk_entry_new();
    c->subject = gtk_entry_new();
    hb = gtk_hbox_new(FALSE, 4);
    gtk_box_pack_start(GTK_BOX(hb), c->to, TRUE, TRUE, 0);
    b = gtk_toggle_button_new_with_label(_("Bcc"));
    gtk_widget_set_tooltip_text(b, _("Show the blind copy field: those recipients are not "
                                     "visible to the others"));
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    g_signal_connect(b, "toggled", G_CALLBACK(on_toggle_bcc), c);
    gtk_box_pack_start(GTK_BOX(hb), b, FALSE, FALSE, 0);
    {
        GtkWidget *l = gtk_label_new_with_mnemonic(_("_To:"));
        gtk_misc_set_alignment(GTK_MISC(l), 1, 0.5);
        gtk_label_set_mnemonic_widget(GTK_LABEL(l), c->to);
        gtk_table_attach(GTK_TABLE(table), l, 0, 1, 1, 2, GTK_FILL, GTK_FILL, 0, 0);
        gtk_table_attach(GTK_TABLE(table), hb, 1, 2, 1, 2, GTK_EXPAND | GTK_FILL, GTK_FILL, 0, 0);
    }
    field(table, 2, _("_Cc:"), c->cc);
    lbcc = field(table, 3, _("_Bcc:"), c->bcc);
    g_object_set_data(G_OBJECT(c->bcc), "label", lbcc);
    gtk_widget_set_no_show_all(c->bcc, TRUE);
    gtk_widget_set_no_show_all(lbcc, TRUE);
    field(table, 4, _("_Subject:"), c->subject);
    attach_completion(c->to);
    attach_completion(c->cc);
    attach_completion(c->bcc);
    gtk_box_pack_start(GTK_BOX(vbox), table, FALSE, FALSE, 0);

    /* cuerpo | adjuntos */
    hpaned = gtk_hpaned_new();
    gtk_container_set_border_width(GTK_CONTAINER(hpaned), 3);
    c->text = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(c->text), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(c->text), 4);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(c->text), 4);
    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), c->text);
    gtk_paned_pack1(GTK_PANED(hpaned), sw, TRUE, FALSE);

    c->attach = gtk_list_store_new(A_N, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING,
                                   G_TYPE_STRING, G_TYPE_OBJECT);
    c->attach_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(c->attach));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(c->attach_view), FALSE);
    col = gtk_tree_view_column_new();
    r = gtk_cell_renderer_pixbuf_new();
    gtk_tree_view_column_pack_start(col, r, FALSE);
    gtk_tree_view_column_add_attribute(col, r, "pixbuf", A_ICON);
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL);
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_add_attribute(col, r, "text", A_NAME);
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "foreground", "#777777", "scale", 0.85, NULL);
    gtk_tree_view_column_pack_start(col, r, FALSE);
    gtk_tree_view_column_add_attribute(col, r, "text", A_SIZE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(c->attach_view), col);
    g_signal_connect(c->attach_view, "key-press-event", G_CALLBACK(on_attach_key), c);
    vb2 = gtk_vbox_new(FALSE, 3);
    {
        GtkWidget *l = gtk_label_new(NULL), *sw2, *rm;
        gtk_label_set_markup(GTK_LABEL(l), _("<b>Attachments</b>"));
        gtk_misc_set_alignment(GTK_MISC(l), 0, 0.5);
        gtk_box_pack_start(GTK_BOX(vb2), l, FALSE, FALSE, 0);
        sw2 = gtk_scrolled_window_new(NULL, NULL);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw2), GTK_POLICY_NEVER,
                                       GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw2), GTK_SHADOW_IN);
        gtk_container_add(GTK_CONTAINER(sw2), c->attach_view);
        gtk_box_pack_start(GTK_BOX(vb2), sw2, TRUE, TRUE, 0);
        rm = gtk_button_new_from_stock(GTK_STOCK_REMOVE);
        gtk_widget_set_tooltip_text(rm, _("Remove the selected attachment (Del)"));
        g_signal_connect(rm, "clicked", G_CALLBACK(on_remove_attachment), c);
        gtk_box_pack_start(GTK_BOX(vb2), rm, FALSE, FALSE, 0);
    }
    c->attach_box = vb2;
    gtk_widget_set_size_request(vb2, 200, -1);
    gtk_paned_pack2(GTK_PANED(hpaned), vb2, FALSE, FALSE);
    gtk_box_pack_start(GTK_BOX(vbox), hpaned, TRUE, TRUE, 0);

    /* barra de estado */
    hb = gtk_hbox_new(FALSE, 6);
    gtk_container_set_border_width(GTK_CONTAINER(hb), 3);
    c->spinner = gtk_spinner_new();
    gtk_widget_set_no_show_all(c->spinner, TRUE);
    gtk_box_pack_start(GTK_BOX(hb), c->spinner, FALSE, FALSE, 0);
    c->status = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(c->status), 0, 0.5);
    gtk_label_set_ellipsize(GTK_LABEL(c->status), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(hb), c->status, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(vbox), hb, FALSE, FALSE, 0);

    /* arrastrar archivos: a toda la ventana y al texto (primero archivos) */
    gtk_drag_dest_set(c->window, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(c->window);
    g_signal_connect(c->window, "drag-data-received", G_CALLBACK(on_window_drop), c);
    tl = gtk_target_list_new(NULL, 0);
    gtk_target_list_add_uri_targets(tl, 1000);
    {
        GtkTargetList *old = gtk_drag_dest_get_target_list(c->text);
        if (old) {
            /* los tipos de texto del cuadro, después de los de archivo */
            GtkTargetList *merged = tl;
            GList         *l;
            for (l = old->list; l; l = l->next) {
                GtkTargetPair *p = l->data;
                gtk_target_list_add(merged, p->target, p->flags, p->info);
            }
        }
        gtk_drag_dest_set_target_list(c->text, tl);
        gtk_target_list_unref(tl);
    }
    g_signal_connect(c->text, "drag-data-received", G_CALLBACK(on_text_drop), c);
}

/* ====================================================================
 * Contenido inicial: responder, reenviar, borrador
 * ==================================================================== */

static void
insert_text(Compose *c, const char *text)
{
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->text));
    GtkTextIter    end;
    gtk_text_buffer_get_end_iter(b, &end);
    gtk_text_buffer_insert(b, &end, text, -1);
}

static void
select_account(Compose *c, const char *id)
{
    guint i;
    for (i = 0; i < c->account_ids->len; i++)
        if (!g_strcmp0(c->account_ids->pdata[i], id)) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(c->from), i);
            return;
        }
}

/* La cuenta a la que se le escribió (si el original iba a una propia) */
static const char *
account_for_message(GMimeMessage *m)
{
    GPtrArray *addrs = g_ptr_array_new_with_free_func(g_free);
    GPtrArray *arr = accounts_get();
    const char *id = NULL;
    guint      i, k;

    collect_addrs(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_TO), addrs);
    collect_addrs(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_CC), addrs);
    collect_addrs(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_FROM), addrs);
    for (k = 0; k < addrs->len && !id; k++)
        for (i = 0; i < arr->len && !id; i++)
            if (!g_ascii_strcasecmp(((Account *) arr->pdata[i])->email, addrs->pdata[k]))
                id = ((Account *) arr->pdata[i])->id;
    g_ptr_array_free(addrs, TRUE);
    return id;
}

static void
signature_block(Compose *c, GString *s)
{
    Account *a = current_account(c);
    if (a && a->signature && *a->signature)
        g_string_append_printf(s, "\n-- \n%s\n", a->signature);
}

static void
fill_from_source(Compose *c, const char *path)
{
    GError       *err = NULL;
    GMimeMessage *m = msg_load(path, &err);
    CryptoInfo   *ci;
    GMimeObject  *root;
    char         *body;
    const char   *subj, *mid;
    GString      *text = g_string_new(NULL);

    if (!m) {
        set_status(c, _("Cannot read the original message: %s"), err ? err->message : "");
        g_clear_error(&err);
        return;
    }
    c->src_msg = m;
    ci = crypto_process(m);
    root = ci->content ? ci->content : g_mime_message_get_mime_part(m);
    body = msg_body_text_obj(root);
    subj = g_mime_message_get_subject(m);
    mid = g_mime_message_get_message_id(m);
    if (!c->src_account || !find_account(c->src_account) ||
        c->mode == COMPOSE_DRAFT || account_for_message(m))
        select_account(c, account_for_message(m) ? account_for_message(m) : c->src_account);
    else
        select_account(c, c->src_account);

    if (c->mode == COMPOSE_REPLY || c->mode == COMPOSE_REPLY_ALL) {
        InternetAddressList *rt = g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_REPLY_TO);
        InternetAddressList *from = g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_FROM);
        InternetAddressList *to_list = (rt && internet_address_list_length(rt)) ? rt : from;
        GPtrArray           *seen = g_ptr_array_new_with_free_func(g_free);
        char                *to = list_without(to_list, seen), *s, *who, *date, *q;
        const char          *refs;

        if (!*to) {   /* era un mensaje propio: responder a los destinatarios */
            g_free(to);
            to = list_without(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_TO), seen);
        }
        gtk_entry_set_text(GTK_ENTRY(c->to), to);
        if (c->mode == COMPOSE_REPLY_ALL) {
            char *cc1 = list_without(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_TO), seen);
            char *cc2 = list_without(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_CC), seen);
            char *cc = g_strjoin(*cc1 && *cc2 ? ", " : "", cc1, cc2, NULL);
            gtk_entry_set_text(GTK_ENTRY(c->cc), cc);
            g_free(cc1); g_free(cc2); g_free(cc);
        }
        addrbook_add_list(to_list);
        s = prefixed_subject(subj, "Re:");
        gtk_entry_set_text(GTK_ENTRY(c->subject), s);
        g_free(s);
        if (mid) {
            c->in_reply_to = g_strdup_printf("<%s>", mid);
            refs = g_mime_object_get_header(GMIME_OBJECT(m), "References");
            c->references = refs ? g_strdup_printf("%s %s", refs, c->in_reply_to)
                                 : g_strdup(c->in_reply_to);
        }
        /* respuesta arriba, firma, y el original citado abajo */
        g_string_append(text, "\n");
        signature_block(c, text);
        who = msg_from_display(m);
        date = msg_date_string(m);
        q = quote_text(body);
        g_string_append_printf(text, "\n");
        g_string_append_printf(text, _("On %s, %s wrote:"), date ? date : "?", who ? who : "?");
        g_string_append_printf(text, "\n%s", q);
        g_free(who); g_free(date); g_free(q); g_free(to);
        g_ptr_array_free(seen, TRUE);
        /* si el original venía cifrado, la respuesta también */
        if (ci->encrypted)
            gtk_toggle_tool_button_set_active(GTK_TOGGLE_TOOL_BUTTON(c->encrypt), TRUE);
    } else if (c->mode == COMPOSE_FORWARD) {
        char      *s = prefixed_subject(subj, "Fwd:");
        char      *who = msg_from_display(m), *date = msg_date_string(m);
        char      *to = msg_addr_list(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_TO));
        GPtrArray *atts = msg_attachments_obj(root);
        guint      i;

        gtk_entry_set_text(GTK_ENTRY(c->subject), s);
        g_string_append(text, "\n");
        signature_block(c, text);
        g_string_append_printf(text, "\n-------- %s --------\n", _("Forwarded Message"));
        g_string_append_printf(text, "%s %s\n", _("From:"), who ? who : "");
        g_string_append_printf(text, "%s %s\n", _("Date:"), date ? date : "");
        g_string_append_printf(text, "%s %s\n", _("Subject:"), subj ? subj : "");
        if (to && *to)
            g_string_append_printf(text, "%s %s\n", _("To:"), to);
        g_string_append_printf(text, "\n%s", body ? body : "");
        for (i = 0; atts && i < atts->len; i++)
            add_attachment_part(c, atts->pdata[i]);
        if (atts)
            g_ptr_array_free(atts, TRUE);
        g_free(s); g_free(who); g_free(date); g_free(to);
    } else if (c->mode == COMPOSE_DRAFT) {
        GPtrArray  *atts = msg_attachments_obj(root);
        const char *did = g_mime_object_get_header(GMIME_OBJECT(m), DRAFT_HDR);
        char       *v;
        guint       i;
        v = msg_addr_list(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_TO));
        gtk_entry_set_text(GTK_ENTRY(c->to), v ? v : "");
        g_free(v);
        v = msg_addr_list(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_CC));
        gtk_entry_set_text(GTK_ENTRY(c->cc), v ? v : "");
        g_free(v);
        v = msg_addr_list(g_mime_message_get_addresses(m, GMIME_ADDRESS_TYPE_BCC));
        gtk_entry_set_text(GTK_ENTRY(c->bcc), v ? v : "");
        g_free(v);
        gtk_entry_set_text(GTK_ENTRY(c->subject), subj ? subj : "");
        if (did) {
            g_free(c->draft_id);
            c->draft_id = g_strdup(did);
        }
        c->in_reply_to = g_strdup(g_mime_object_get_header(GMIME_OBJECT(m), "In-Reply-To"));
        c->references = g_strdup(g_mime_object_get_header(GMIME_OBJECT(m), "References"));
        g_string_append(text, body ? body : "");
        for (i = 0; atts && i < atts->len; i++)
            add_attachment_part(c, atts->pdata[i]);
        if (atts)
            g_ptr_array_free(atts, TRUE);
    }
    insert_text(c, text->str);
    g_string_free(text, TRUE);
    g_free(body);
    crypto_info_free(ci);   /* el contenido descifrado sigue vivo en los adjuntos */
}

void
compose_open(GtkWindow *parent, ComposeMode mode, const char *path, const char *account_id,
             const char *folder, guint32 uid)
{
    Compose       *c = g_new0(Compose, 1);
    GtkTextBuffer *buf;
    GtkTextIter    start;
    Account       *def = accounts_default();

    c->mode = mode;
    c->src_account = g_strdup(account_id);
    c->src_folder = g_strdup(folder);
    c->src_uid = uid;
    c->draft_id = g_strdup_printf("%08x%08x", g_random_int(), g_random_int());
    build_window(c, parent);

    select_account(c, account_id && find_account(account_id) ? account_id
                      : def ? def->id : NULL);
    if (gtk_combo_box_get_active(GTK_COMBO_BOX(c->from)) < 0 && c->account_ids->len)
        gtk_combo_box_set_active(GTK_COMBO_BOX(c->from), 0);

    if (path && mode != COMPOSE_NEW) {
        fill_from_source(c, path);
    } else {
        GString *t = g_string_new("\n");
        signature_block(c, t);
        insert_text(c, t->str);
        g_string_free(t, TRUE);
    }
    if (*gtk_entry_get_text(GTK_ENTRY(c->bcc)))
        gtk_widget_show(c->bcc);

#ifdef HAVE_GTKSPELL
    {
        gboolean on;
        spell_load(&c->spell_lang, &on);
        if (!c->spell_lang)
            c->spell_lang = default_lang();
        if (c->spell_lang) {
            char *nice = lang_name(c->spell_lang);
            gtk_tool_button_set_label(GTK_TOOL_BUTTON(c->lang_btn), nice);
            g_free(nice);
        }
        gtk_toggle_tool_button_set_active(GTK_TOGGLE_TOOL_BUTTON(c->spell_btn),
                                          on && c->spell_lang);
        spell_apply(c);
        g_signal_connect(c->spell_btn, "toggled", G_CALLBACK(on_spell_toggled), c);
    }
#endif

    buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->text));
    gtk_text_buffer_get_start_iter(buf, &start);
    gtk_text_buffer_place_cursor(buf, &start);
    g_signal_connect(buf, "changed", G_CALLBACK(on_changed), c);
    g_signal_connect(c->to, "changed", G_CALLBACK(on_changed), c);
    g_signal_connect(c->cc, "changed", G_CALLBACK(on_changed), c);
    g_signal_connect(c->bcc, "changed", G_CALLBACK(on_changed), c);
    g_signal_connect(c->subject, "changed", G_CALLBACK(on_changed), c);
    c->modified = FALSE;

    gtk_widget_show_all(c->window);
    update_attach_box(c);
    if (mode == COMPOSE_NEW || mode == COMPOSE_FORWARD)
        gtk_widget_grab_focus(c->to);
    else
        gtk_widget_grab_focus(c->text);
}
