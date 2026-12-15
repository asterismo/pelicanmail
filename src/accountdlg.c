/* accountdlg.c - asistente de nueva cuenta y diálogo de cuentas
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include "accountdlg.h"
#include "probe.h"
#include "imap.h"
#include "i18n.h"
#include "netlog.h"

/* ====================================================================
 * Formulario de cuenta (compartido por el asistente y el editor)
 * ==================================================================== */

typedef struct {
    /* identidad */
    GtkWidget *name, *fullname, *email, *password, *remember;
    /* entrada */
    GtkWidget *proto, *in_server, *in_port, *in_sec, *in_user, *in_note;
    /* salida */
    GtkWidget *smtp_server, *smtp_port, *smtp_sec, *smtp_auth, *smtp_same;
    GtkWidget *smtp_user, *smtp_password, *smtp_login_box;
    /* firma */
    GtkWidget *signature;
    /* detección y prueba de servidores */
    GtkWidget    *in_combo, *smtp_combo;
    GtkListStore *in_store, *smtp_store;
    GtkWidget    *spinner, *detect_btn, *detect_label, *smtp_test_label;
    GCancellable *cancel;
    /* estado */
    int        last_in_default, last_smtp_default;
    char      *guessed_for;     /* dirección para la que ya se adivinó */
    GtkWidget *provider_label;  /* aviso en el asistente */
} AccountForm;

static GtkWidget *
form_table(int rows)
{
    GtkWidget *t = gtk_table_new(rows, 2, FALSE);
    gtk_table_set_row_spacings(GTK_TABLE(t), 6);
    gtk_table_set_col_spacings(GTK_TABLE(t), 10);
    gtk_container_set_border_width(GTK_CONTAINER(t), 12);
    return t;
}

static void
form_row(GtkWidget *table, int row, const char *label, GtkWidget *w, const char *tip)
{
    GtkWidget *l = gtk_label_new_with_mnemonic(label);
    gtk_misc_set_alignment(GTK_MISC(l), 1, 0.5);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), w);
    gtk_table_attach(GTK_TABLE(table), l, 0, 1, row, row + 1, GTK_FILL, GTK_FILL, 0, 0);
    gtk_table_attach(GTK_TABLE(table), w, 1, 2, row, row + 1,
                     GTK_EXPAND | GTK_FILL, GTK_FILL, 0, 0);
    if (tip)
        gtk_widget_set_tooltip_text(w, tip);
}

static GtkWidget *
sec_combo(void)
{
    GtkWidget *c = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), "SSL/TLS");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), "STARTTLS");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), _("None (insecure)"));
    return c;
}

static GtkWidget *
port_spin(void)
{
    GtkWidget *s = gtk_spin_button_new_with_range(1, 65535, 1);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(s), 0);
    return s;
}

static const char *
entry_text(GtkWidget *e)
{
    return gtk_entry_get_text(GTK_ENTRY(e));
}

/* Si el puerto era el de fábrica, se actualiza al cambiar protocolo o
 * seguridad; si el usuario lo cambió a mano, se respeta. */
static void
update_in_port(GtkWidget *w, AccountForm *f)
{
    int cur = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(f->in_port));
    int def = account_default_port(FALSE,
                  gtk_combo_box_get_active(GTK_COMBO_BOX(f->proto)),
                  gtk_combo_box_get_active(GTK_COMBO_BOX(f->in_sec)));
    if (cur == f->last_in_default || cur == 0)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(f->in_port), def);
    f->last_in_default = def;
}

static void
update_smtp_port(GtkWidget *w, AccountForm *f)
{
    int cur = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(f->smtp_port));
    int def = account_default_port(TRUE, 0,
                  gtk_combo_box_get_active(GTK_COMBO_BOX(f->smtp_sec)));
    if (cur == f->last_smtp_default || cur == 0)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(f->smtp_port), def);
    f->last_smtp_default = def;
}

static void
update_sensitivity(GtkWidget *w, AccountForm *f)
{
    gboolean auth = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f->smtp_auth));
    gboolean same = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f->smtp_same));
    gboolean rem = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f->remember));

    gtk_widget_set_sensitive(f->smtp_same, auth);
    gtk_widget_set_sensitive(f->smtp_login_box, auth && !same);
    gtk_widget_set_sensitive(f->smtp_password, auth && !same && rem);
    gtk_widget_set_sensitive(f->password, rem);
}

/* Combo con entrada: lista los servidores encontrados (host + detalle)
 * y deja escribir uno personalizado */
enum { S_HOST, S_PORT, S_SEC, S_PROTO, S_DETAIL, S_N };

static GtkWidget *
server_combo(GtkListStore **store_out)
{
    GtkListStore    *st = gtk_list_store_new(S_N, G_TYPE_STRING, G_TYPE_INT, G_TYPE_INT,
                                             G_TYPE_INT, G_TYPE_STRING);
    GtkWidget       *c = gtk_combo_box_new_with_model_and_entry(GTK_TREE_MODEL(st));
    GtkCellRenderer *r = gtk_cell_renderer_text_new();

    gtk_combo_box_set_entry_text_column(GTK_COMBO_BOX(c), S_HOST);
    g_object_set(r, "foreground", "#666666", "xpad", 8, NULL);
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(c), r, FALSE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(c), r, "text", S_DETAIL);
    g_object_unref(st);
    *store_out = st;
    return c;
}

static void
on_in_combo_changed(GtkComboBox *c, AccountForm *f)
{
    GtkTreeIter it;
    int         port, sec, proto;

    if (!gtk_combo_box_get_active_iter(c, &it))
        return;   /* escrito a mano: personalizado */
    gtk_tree_model_get(GTK_TREE_MODEL(f->in_store), &it,
                       S_PORT, &port, S_SEC, &sec, S_PROTO, &proto, -1);
    gtk_combo_box_set_active(GTK_COMBO_BOX(f->proto), proto);
    gtk_combo_box_set_active(GTK_COMBO_BOX(f->in_sec), sec);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(f->in_port), port);
}

static void
on_smtp_combo_changed(GtkComboBox *c, AccountForm *f)
{
    GtkTreeIter it;
    int         port, sec;

    if (!gtk_combo_box_get_active_iter(c, &it))
        return;
    gtk_tree_model_get(GTK_TREE_MODEL(f->smtp_store), &it,
                       S_PORT, &port, S_SEC, &sec, -1);
    gtk_combo_box_set_active(GTK_COMBO_BOX(f->smtp_sec), sec);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(f->smtp_port), port);
}

static void
fill_store(GtkListStore *st, GPtrArray *found)
{
    guint i;

    gtk_list_store_clear(st);
    for (i = 0; i < found->len; i++) {
        ProbeCand  *c = found->pdata[i];
        GtkTreeIter it;
        char       *detail = c->smtp
            ? g_strdup_printf("%d · %s%s", c->port, probe_sec_name(c->sec),
                              c->from_srv ? _(" · announced by the domain") : "")
            : g_strdup_printf("%s · %d · %s%s", account_proto_name(c->proto), c->port,
                              probe_sec_name(c->sec),
                              c->from_srv ? _(" · announced by the domain") : "");
        gtk_list_store_append(st, &it);
        gtk_list_store_set(st, &it, S_HOST, c->host, S_PORT, c->port, S_SEC, c->sec,
                           S_PROTO, c->proto, S_DETAIL, detail, -1);
        g_free(detail);
    }
}

static GCancellable *
form_cancel(AccountForm *f)
{
    if (!f->cancel)
        f->cancel = g_cancellable_new();
    return f->cancel;
}

static void
form_cleanup(AccountForm *f)
{
    if (f->cancel) {
        g_cancellable_cancel(f->cancel);   /* nada llega después de cerrar */
        g_object_unref(f->cancel);
        f->cancel = NULL;
    }
}

static void
detect_done(GPtrArray *in, GPtrArray *out, gpointer data)
{
    AccountForm *f = data;
    char        *m;

    gtk_spinner_stop(GTK_SPINNER(f->spinner));
    gtk_widget_hide(f->spinner);
    gtk_widget_set_sensitive(f->detect_btn, TRUE);

    fill_store(f->in_store, in);
    fill_store(f->smtp_store, out);
    if (in->len)
        gtk_combo_box_set_active(GTK_COMBO_BOX(f->in_combo), 0);
    if (out->len)
        gtk_combo_box_set_active(GTK_COMBO_BOX(f->smtp_combo), 0);

    if (in->len && out->len)
        m = g_markup_printf_escaped(
            _("<b>✓ Servers found.</b> Receive: %s (%d); send: %s (%d). "
              "There are more options in the drop-down list."),
            ((ProbeCand *) in->pdata[0])->host, ((ProbeCand *) in->pdata[0])->port,
            ((ProbeCand *) out->pdata[0])->host, ((ProbeCand *) out->pdata[0])->port);
    else if (in->len || out->len)
        m = g_strdup(
            in->len ? _("<b>Only the server to receive mail was found.</b> Fill in the other "
                              "one by hand with your provider's details.")
                          : _("<b>Only the server to send mail was found.</b> Fill in the other "
                              "one by hand with your provider's details."));
    else
        m = g_markup_printf_escaped(
            _("<b>No servers found</b> with the usual names. Enter your "
              "provider's (custom); they are usually on its help page."));
    gtk_label_set_markup(GTK_LABEL(f->detect_label), m);
    g_free(m);
}

static void
start_detect(AccountForm *f)
{
    const char *email = entry_text(f->email);
    const char *at = strrchr(email, '@');
    char       *m;

    if (!at || !strchr(at + 1, '.')) {
        gtk_label_set_text(GTK_LABEL(f->detect_label),
                           _("First enter your email address."));
        return;
    }
    gtk_widget_set_sensitive(f->detect_btn, FALSE);
    gtk_widget_show(f->spinner);
    gtk_spinner_start(GTK_SPINNER(f->spinner));
    m = g_markup_printf_escaped(_("Looking for the servers of <b>%s</b>…"), at + 1);
    gtk_label_set_markup(GTK_LABEL(f->detect_label), m);
    g_free(m);
    probe_domain(at + 1, form_cancel(f), detect_done, f);
}

static void
on_detect_clicked(GtkButton *b, AccountForm *f)
{
    start_detect(f);
}

static void
test_done(gboolean ok, const char *error, gpointer data)
{
    GtkWidget *label = data;
    char      *host = g_object_steal_data(G_OBJECT(label), "probando");
    char      *m = ok
        ? g_markup_printf_escaped(_("<b>✓</b> %s answers."), host)
        : g_markup_printf_escaped(_("<b>✗</b> %s does not answer: %s"), host, error);
    gtk_label_set_markup(GTK_LABEL(label), m);
    g_free(m);
    g_free(host);
}

static void
start_test(AccountForm *f, GtkWidget *label, GtkWidget *server, GtkWidget *port)
{
    const char *host = entry_text(server);
    int         p = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(port));
    char       *what;

    if (!*host) {
        gtk_label_set_text(GTK_LABEL(label), _("The server is missing."));
        return;
    }
    what = g_strdup_printf("%s:%d", host, p);
    gtk_label_set_text(GTK_LABEL(label), _("Testing…"));
    g_object_set_data_full(G_OBJECT(label), "probando", what, g_free);
    probe_one(host, p, form_cancel(f), test_done, label);
}

/* ---- prueba IMAP real: conecta, negocia TLS y sale ---- */

typedef struct {
    char            *host;
    int              port;
    AccountSecurity  sec, used;
    gboolean         ok, cert_untrusted;
    char            *error;
    AccountForm     *f;
    GtkWidget       *label;
} ImapTest;

static void
imap_test_thread(GTask *task, gpointer src, gpointer data, GCancellable *cancel)
{
    ImapTest *t = data;
    GError   *e = NULL;
    char     *fpr = NULL, *info = NULL;

    netlog_set_who(_("Connection test"));
    t->used = t->sec;
    t->ok = imap_test(t->host, t->port, t->sec, NULL, cancel, &fpr, &info, &t->used, &e);
    if (!t->ok && g_error_matches(e, IMAP_ERROR, IMAP_ERROR_CERT)) {
        /* TLS anduvo; solo falta aceptar el certificado (se pregunta al conectar) */
        t->ok = TRUE;
        t->cert_untrusted = TRUE;
    } else if (!t->ok) {
        t->error = g_strdup(e ? e->message : _("unknown error"));
    }
    g_clear_error(&e);
    g_free(fpr);
    g_free(info);
    g_task_return_boolean(task, TRUE);
}

static void
imap_test_done(GObject *src, GAsyncResult *res, gpointer data)
{
    ImapTest *t = g_task_get_task_data(G_TASK(res));
    char     *m;

    if (g_cancellable_is_cancelled(g_task_get_cancellable(G_TASK(res))))
        return;   /* el formulario ya se cerró */
    if (!t->ok) {
        m = g_markup_printf_escaped("<b>✗</b> %s:%d: %s", t->host, t->port, t->error);
    } else if (t->used != t->sec) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(t->f->in_sec), t->used);
        m = g_markup_printf_escaped(_("<b>✓</b> %s:%d answers, but it uses "
                                      "%s: already corrected."),
                                    t->host, t->port,
                                    t->used == SEC_SSL ? "SSL/TLS" : "STARTTLS");
    } else if (t->cert_untrusted) {
        m = g_markup_printf_escaped(_("<b>✓</b> %s:%d encrypts fine. Its "
                                      "certificate is not signed by a "
                                      "known authority: you will be asked "
                                      "to accept it when connecting."), t->host, t->port);
    } else {
        m = g_markup_printf_escaped(_("<b>✓</b> %s:%d answers and the "
                                      "encrypted connection works."), t->host, t->port);
    }
    gtk_label_set_markup(GTK_LABEL(t->label), m);
    g_free(m);
}

static void
imap_test_free(gpointer data)
{
    ImapTest *t = data;
    g_free(t->host);
    g_free(t->error);
    g_free(t);
}

static void
on_test_in(GtkButton *b, AccountForm *f)
{
    AccountSecurity sec = gtk_combo_box_get_active(GTK_COMBO_BOX(f->in_sec));
    ImapTest       *t;
    GTask          *task;

    if (gtk_combo_box_get_active(GTK_COMBO_BOX(f->proto)) != PROTO_IMAP || sec == SEC_NONE) {
        start_test(f, f->detect_label, f->in_server, f->in_port);
        return;
    }
    if (!*entry_text(f->in_server)) {
        gtk_label_set_text(GTK_LABEL(f->detect_label), _("The server is missing."));
        return;
    }
    t = g_new0(ImapTest, 1);
    t->host = g_strdup(entry_text(f->in_server));
    t->port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(f->in_port));
    t->sec = sec;
    t->f = f;
    t->label = f->detect_label;
    gtk_label_set_text(GTK_LABEL(f->detect_label), _("Testing the encrypted connection…"));
    task = g_task_new(NULL, form_cancel(f), imap_test_done, NULL);
    g_task_set_task_data(task, t, imap_test_free);
    g_task_run_in_thread(task, imap_test_thread);
    g_object_unref(task);
}

static void
on_test_smtp(GtkButton *b, AccountForm *f)
{
    start_test(f, f->smtp_test_label, f->smtp_server, f->smtp_port);
}

static GtkWidget *
password_entry(void)
{
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(e), FALSE);
    return e;
}

static GtkWidget *
build_identity(AccountForm *f, gboolean with_password)
{
    GtkWidget *t = form_table(6);
    int        r = 0;

    f->fullname = gtk_entry_new();
    form_row(t, r++, _("Your _name:"), f->fullname,
             _("The name recipients see, e.g. “Ana Pérez”"));
    f->email = gtk_entry_new();
    form_row(t, r++, _("_Email:"), f->email, _("Your address, e.g. ana@example.org"));
    f->password = password_entry();
    if (with_password)
        form_row(t, r++, _("_Password:"), f->password, NULL);
    f->remember = gtk_check_button_new_with_mnemonic(_("_Remember the password"));
    gtk_widget_set_tooltip_text(f->remember,
        _("It is saved in ~/.config/pelicanmail/passwords, a file only "
          "your user can read. If you don't remember it, it will be asked "
          "for when connecting."));
    if (with_password) {   /* en el editor va en la pestaña Recepción */
        gtk_table_attach(GTK_TABLE(t), f->remember, 1, 2, r, r + 1, GTK_FILL, GTK_FILL, 0, 0);
        r++;
    }
    f->name = gtk_entry_new();
    form_row(t, r++, _("A_ccount name:"), f->name,
             _("How the account shows in PelicanMail, e.g. “Personal” or “University”"));
    g_signal_connect(f->remember, "toggled", G_CALLBACK(update_sensitivity), f);
    return t;
}

static GtkWidget *
build_incoming(AccountForm *f, gboolean with_password)
{
    GtkWidget *t = form_table(10), *hb;
    int        r = 0;

    f->proto = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(f->proto),
                                   _("IMAP (mail stays on the server)"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(f->proto),
                                   _("POP3 (downloaded to this computer)"));
    form_row(t, r++, _("_Protocol:"), f->proto, NULL);
    f->in_combo = server_combo(&f->in_store);
    f->in_server = gtk_bin_get_child(GTK_BIN(f->in_combo));
    form_row(t, r++, _("_Server:"), f->in_combo,
             _("Choose one of those found or enter yours"));
    g_signal_connect(f->in_combo, "changed", G_CALLBACK(on_in_combo_changed), f);
    hb = gtk_hbox_new(FALSE, 10);
    f->in_sec = sec_combo();
    f->in_port = port_spin();
    gtk_box_pack_start(GTK_BOX(hb), f->in_sec, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), gtk_label_new(_("Port:")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), f->in_port, FALSE, FALSE, 0);
    form_row(t, r++, _("S_ecurity:"), hb, NULL);
    f->in_user = gtk_entry_new();
    form_row(t, r++, _("_User name:"), f->in_user,
             _("It is almost always the full email address"));
    if (with_password) {
        /* en el editor la contraseña va acá; en el asistente, en la identidad */
        form_row(t, r++, _("_Password:"), f->password, NULL);
        gtk_table_attach(GTK_TABLE(t), f->remember, 1, 2, r, r + 1,
                         GTK_FILL, GTK_FILL, 0, 0);
        r++;
    }
    {
        /* detectar servidores y probar la conexión */
        GtkWidget *hb2 = gtk_hbox_new(FALSE, 6), *tb;
        f->detect_btn = gtk_button_new_with_mnemonic(_("_Detect servers"));
        gtk_button_set_image(GTK_BUTTON(f->detect_btn),
            gtk_image_new_from_stock(GTK_STOCK_FIND, GTK_ICON_SIZE_BUTTON));
        gtk_widget_set_tooltip_text(f->detect_btn,
            _("Looks in the domain's DNS and tries imap., mail., pop., smtp. on the usual ports"));
        g_signal_connect(f->detect_btn, "clicked", G_CALLBACK(on_detect_clicked), f);
        tb = gtk_button_new_with_mnemonic(_("_Test connection"));
        g_signal_connect(tb, "clicked", G_CALLBACK(on_test_in), f);
        gtk_box_pack_start(GTK_BOX(hb2), f->detect_btn, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb2), tb, FALSE, FALSE, 0);
        f->spinner = gtk_spinner_new();
        gtk_box_pack_start(GTK_BOX(hb2), f->spinner, FALSE, FALSE, 0);
        gtk_widget_set_no_show_all(f->spinner, TRUE);
        gtk_table_attach(GTK_TABLE(t), hb2, 1, 2, r, r + 1, GTK_FILL, GTK_FILL, 0, 4);
        r++;
        f->detect_label = gtk_label_new(NULL);
        gtk_label_set_line_wrap(GTK_LABEL(f->detect_label), TRUE);
        gtk_misc_set_alignment(GTK_MISC(f->detect_label), 0, 0);
        gtk_widget_set_size_request(f->detect_label, 380, -1);
        gtk_table_attach(GTK_TABLE(t), f->detect_label, 0, 2, r, r + 1,
                         GTK_FILL, GTK_FILL, 0, 2);
        r++;
    }
    f->in_note = gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(f->in_note), TRUE);
    gtk_misc_set_alignment(GTK_MISC(f->in_note), 0, 0);
    gtk_widget_set_size_request(f->in_note, 380, -1);
    gtk_table_attach(GTK_TABLE(t), f->in_note, 0, 2, r, r + 1,
                     GTK_FILL, GTK_FILL, 0, 6);

    g_signal_connect(f->proto, "changed", G_CALLBACK(update_in_port), f);
    g_signal_connect(f->in_sec, "changed", G_CALLBACK(update_in_port), f);
    return t;
}

static GtkWidget *
build_outgoing(AccountForm *f)
{
    GtkWidget *t = form_table(7), *hb, *lt;
    int        r = 0;

    f->smtp_combo = server_combo(&f->smtp_store);
    f->smtp_server = gtk_bin_get_child(GTK_BIN(f->smtp_combo));
    form_row(t, r++, _("_SMTP server:"), f->smtp_combo,
             _("Choose one of those found or enter yours"));
    g_signal_connect(f->smtp_combo, "changed", G_CALLBACK(on_smtp_combo_changed), f);
    hb = gtk_hbox_new(FALSE, 10);
    f->smtp_sec = sec_combo();
    f->smtp_port = port_spin();
    gtk_box_pack_start(GTK_BOX(hb), f->smtp_sec, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), gtk_label_new(_("Port:")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), f->smtp_port, FALSE, FALSE, 0);
    form_row(t, r++, _("S_ecurity:"), hb, NULL);
    f->smtp_auth = gtk_check_button_new_with_mnemonic(_("The server requires _authentication"));
    gtk_table_attach(GTK_TABLE(t), f->smtp_auth, 1, 2, r, r + 1, GTK_FILL, GTK_FILL, 0, 0);
    r++;
    f->smtp_same = gtk_check_button_new_with_mnemonic(
        _("Use the _same user name and password as for receiving"));
    gtk_table_attach(GTK_TABLE(t), f->smtp_same, 1, 2, r, r + 1, GTK_FILL, GTK_FILL, 0, 0);
    r++;

    lt = form_table(2);
    gtk_container_set_border_width(GTK_CONTAINER(lt), 0);
    f->smtp_user = gtk_entry_new();
    form_row(lt, 0, _("_User name:"), f->smtp_user, NULL);
    f->smtp_password = password_entry();
    form_row(lt, 1, _("Pass_word:"), f->smtp_password, NULL);
    f->smtp_login_box = lt;
    gtk_table_attach(GTK_TABLE(t), lt, 0, 2, r, r + 1, GTK_FILL, GTK_FILL, 0, 0);
    r++;
    {
        GtkWidget *hb2 = gtk_hbox_new(FALSE, 8);
        GtkWidget *tb = gtk_button_new_with_mnemonic(_("_Test connection"));
        g_signal_connect(tb, "clicked", G_CALLBACK(on_test_smtp), f);
        f->smtp_test_label = gtk_label_new(NULL);
        gtk_label_set_line_wrap(GTK_LABEL(f->smtp_test_label), TRUE);
        gtk_misc_set_alignment(GTK_MISC(f->smtp_test_label), 0, 0.5);
        gtk_box_pack_start(GTK_BOX(hb2), tb, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb2), f->smtp_test_label, TRUE, TRUE, 0);
        gtk_table_attach(GTK_TABLE(t), hb2, 1, 2, r, r + 1, GTK_FILL, GTK_FILL, 0, 4);
    }

    g_signal_connect(f->smtp_sec, "changed", G_CALLBACK(update_smtp_port), f);
    g_signal_connect(f->smtp_auth, "toggled", G_CALLBACK(update_sensitivity), f);
    g_signal_connect(f->smtp_same, "toggled", G_CALLBACK(update_sensitivity), f);
    return t;
}

static GtkWidget *
build_signature(AccountForm *f)
{
    GtkWidget *vb = gtk_vbox_new(FALSE, 6), *sw, *l;

    gtk_container_set_border_width(GTK_CONTAINER(vb), 12);
    l = gtk_label_new(_("It is added at the end of each message, after “-- ”."));
    gtk_misc_set_alignment(GTK_MISC(l), 0, 0.5);
    gtk_box_pack_start(GTK_BOX(vb), l, FALSE, FALSE, 0);
    f->signature = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(f->signature), GTK_WRAP_WORD_CHAR);
    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), f->signature);
    gtk_widget_set_size_request(sw, -1, 120);
    gtk_box_pack_start(GTK_BOX(vb), sw, TRUE, TRUE, 0);
    return vb;
}

static void
form_load_servers(AccountForm *f, const Account *a)
{
    gtk_combo_box_set_active(GTK_COMBO_BOX(f->proto), a->in_proto);
    gtk_combo_box_set_active(GTK_COMBO_BOX(f->in_sec), a->in_security);
    gtk_entry_set_text(GTK_ENTRY(f->in_server), a->in_server ? a->in_server : "");
    f->last_in_default = account_default_port(FALSE, a->in_proto, a->in_security);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(f->in_port), a->in_port);
    gtk_entry_set_text(GTK_ENTRY(f->in_user), a->in_user ? a->in_user : "");

    gtk_entry_set_text(GTK_ENTRY(f->smtp_server), a->smtp_server ? a->smtp_server : "");
    gtk_combo_box_set_active(GTK_COMBO_BOX(f->smtp_sec), a->smtp_security);
    f->last_smtp_default = account_default_port(TRUE, 0, a->smtp_security);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(f->smtp_port), a->smtp_port);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(f->smtp_auth), a->smtp_auth);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(f->smtp_same), a->smtp_same_login);
    gtk_entry_set_text(GTK_ENTRY(f->smtp_user), a->smtp_user ? a->smtp_user : "");
    gtk_entry_set_text(GTK_ENTRY(f->smtp_password), a->smtp_password ? a->smtp_password : "");

    {
        const char *note = account_provider_note(a->email);
        gtk_label_set_text(GTK_LABEL(f->in_note), note ? note : "");
    }
    update_sensitivity(NULL, f);
}

static void
form_load(AccountForm *f, const Account *a)
{
    gtk_entry_set_text(GTK_ENTRY(f->name), a->name ? a->name : "");
    gtk_entry_set_text(GTK_ENTRY(f->fullname), a->fullname ? a->fullname : "");
    gtk_entry_set_text(GTK_ENTRY(f->email), a->email ? a->email : "");
    gtk_entry_set_text(GTK_ENTRY(f->password), a->in_password ? a->in_password : "");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(f->remember), a->remember_password);
    form_load_servers(f, a);
    if (f->signature) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(f->signature));
        gtk_text_buffer_set_text(b, a->signature ? a->signature : "", -1);
    }
}

static char *
strip_dup(const char *s)
{
    return g_strstrip(g_strdup(s ? s : ""));
}

static void
form_store(AccountForm *f, Account *a)
{
#define SET(field, w) do { g_free(a->field); a->field = strip_dup(entry_text(w)); } while (0)
    SET(name, f->name);
    SET(fullname, f->fullname);
    SET(email, f->email);
    SET(in_server, f->in_server);
    SET(in_user, f->in_user);
    SET(smtp_server, f->smtp_server);
    SET(smtp_user, f->smtp_user);
#undef SET
    if (!*a->name) {   /* sin nombre: el dominio, p. ej. «gmail.com» */
        const char *at = strrchr(a->email, '@');
        g_free(a->name);
        a->name = g_strdup(at ? at + 1 : a->email);
    }
    a->remember_password = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f->remember));
    g_free(a->in_password);
    a->in_password = g_strdup(entry_text(f->password));
    g_free(a->smtp_password);
    a->smtp_password = g_strdup(entry_text(f->smtp_password));

    a->in_proto = gtk_combo_box_get_active(GTK_COMBO_BOX(f->proto));
    a->in_security = gtk_combo_box_get_active(GTK_COMBO_BOX(f->in_sec));
    a->in_port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(f->in_port));
    a->smtp_security = gtk_combo_box_get_active(GTK_COMBO_BOX(f->smtp_sec));
    a->smtp_port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(f->smtp_port));
    a->smtp_auth = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f->smtp_auth));
    a->smtp_same_login = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f->smtp_same));

    if (f->signature) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(f->signature));
        GtkTextIter    s, e;
        gtk_text_buffer_get_bounds(b, &s, &e);
        g_free(a->signature);
        a->signature = gtk_text_buffer_get_text(b, &s, &e, FALSE);
    }
}

static gboolean
email_looks_valid(const char *e)
{
    const char *at = strchr(e, '@');
    return at && at != e && strchr(at + 1, '.') && !strchr(at + 1, '@') &&
           !strchr(e, ' ') && at[strlen(at) - 1] != '.';
}

/* Mensaje de error, o NULL si está todo bien */
static const char *
form_validate(AccountForm *f)
{
    if (!email_looks_valid(entry_text(f->email)))
        return _("The email address does not look valid.");
    if (!*entry_text(f->in_server))
        return _("The incoming server is missing.");
    if (!*entry_text(f->in_user))
        return _("The incoming server user name is missing.");
    if (!*entry_text(f->smtp_server))
        return _("The outgoing server (SMTP) is missing.");
    return NULL;
}

static void
error_dialog(GtkWindow *parent, const char *msg, const char *detail)
{
    GtkWidget *d = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL,
                                          GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                          "%s", msg);
    if (detail)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static gboolean
confirm_insecure(GtkWindow *parent, Account *a)
{
    GtkWidget *d;
    gint       r;

    if (a->in_security != SEC_NONE && a->smtp_security != SEC_NONE)
        return TRUE;
    d = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING,
                               GTK_BUTTONS_NONE,
                               _("This account connects without encryption."));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        _("Your user name, your password and your mail would travel in "
          "plain sight of anyone on the network. Use SSL/TLS or STARTTLS "
          "unless you know what you are doing (for example, a local "
          "server)."));
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Review"), GTK_RESPONSE_CANCEL,
                           _("Save _anyway"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    return r == GTK_RESPONSE_ACCEPT;
}

/* ====================================================================
 * Asistente
 * ==================================================================== */

enum { PAGE_INTRO, PAGE_IDENTITY, PAGE_INCOMING, PAGE_OUTGOING, PAGE_SUMMARY };

typedef struct {
    AccountForm  f;
    GtkWidget   *assistant;
    GtkWidget   *pages[5];
    GtkWidget   *summary;
    Account     *acc;
    gboolean     applied;
} Wizard;

static void
identity_changed(GtkWidget *w, Wizard *wz)
{
    gboolean ok = email_looks_valid(entry_text(wz->f.email)) &&
                  *entry_text(wz->f.fullname);
    gtk_assistant_set_page_complete(GTK_ASSISTANT(wz->assistant),
                                    wz->pages[PAGE_IDENTITY], ok);
}

static void
servers_changed(GtkWidget *w, Wizard *wz)
{
    gtk_assistant_set_page_complete(GTK_ASSISTANT(wz->assistant),
        wz->pages[PAGE_INCOMING],
        *entry_text(wz->f.in_server) && *entry_text(wz->f.in_user));
    gtk_assistant_set_page_complete(GTK_ASSISTANT(wz->assistant),
        wz->pages[PAGE_OUTGOING], *entry_text(wz->f.smtp_server) != '\0');
}

static const char *
sec_name(AccountSecurity s)
{
    return s == SEC_SSL ? "SSL/TLS" : s == SEC_STARTTLS ? "STARTTLS" : _("unencrypted");
}

static void
on_prepare(GtkAssistant *as, GtkWidget *page, Wizard *wz)
{
    if (page == wz->pages[PAGE_INCOMING]) {
        const char *email = entry_text(wz->f.email);
        /* adivinar servidores solo si la dirección cambió */
        if (g_strcmp0(email, wz->f.guessed_for) != 0) {
            const char *prov;
            char       *m;
            Account    *tmp = account_new();

            tmp->email = g_strstrip(g_strdup(email));
            prov = account_guess_servers(tmp);
            form_load_servers(&wz->f, tmp);
            gtk_list_store_clear(wz->f.in_store);
            gtk_list_store_clear(wz->f.smtp_store);
            gtk_label_set_text(GTK_LABEL(wz->f.detect_label), "");
            if (prov) {
                m = g_markup_printf_escaped(
                    _("<b>Your provider was recognized: %s.</b> The "
                      "details were filled in; normally there is nothing "
                      "to change."), prov);
            } else {
                m = g_markup_printf_escaped(
                    _("Your provider is not known, so <b>its servers are "
                      "looked up</b> (DNS and typical names like imap., "
                      "mail. or smtp.). You can also enter them by hand."));
                start_detect(&wz->f);
            }
            gtk_label_set_markup(GTK_LABEL(wz->f.provider_label), m);
            g_free(m);
            account_free(tmp);
            g_free(wz->f.guessed_for);
            wz->f.guessed_for = g_strdup(email);
        }
        servers_changed(NULL, wz);
    } else if (page == wz->pages[PAGE_SUMMARY]) {
        Account *a = account_new();
        char    *m, *smtp_login;

        form_store(&wz->f, a);
        smtp_login = !a->smtp_auth ? g_strdup(_("no authentication"))
                   : a->smtp_same_login ? g_strdup(_("same user name as for receiving"))
                   : g_strdup_printf(_("user %s"), a->smtp_user);
        m = g_markup_printf_escaped(
            _("<b>%s</b> &lt;%s&gt;\n\n<b>Receive:</b> %s on %s:%d (%s)\n  "
              "        user %s\n<b>Send:</b> SMTP on %s:%d (%s)\n          "
              "%s\n\n<b>Password:</b> %s\n\nPress <b>Apply</b> to save the "
              "account. You can change everything later in <i>Edit → "
              "Accounts</i>."),
            a->fullname, a->email,
            account_proto_name(a->in_proto), a->in_server, a->in_port,
            sec_name(a->in_security), a->in_user,
            a->smtp_server, a->smtp_port, sec_name(a->smtp_security), smtp_login,
            !a->remember_password ? _("not saved; it will be asked for when connecting")
            : (a->in_password && *a->in_password)
              ? _("saved in ~/.config/pelicanmail/passwords (only you can read it)")
              : _("you did not enter it; it will be asked for when connecting"));
        gtk_label_set_markup(GTK_LABEL(wz->summary), m);
        g_free(m);
        g_free(smtp_login);
        account_free(a);
    }
}

static void
on_apply(GtkAssistant *as, Wizard *wz)
{
    GError *err = NULL;

    wz->acc = account_new();
    form_store(&wz->f, wz->acc);
    if (!confirm_insecure(GTK_WINDOW(as), wz->acc)) {
        account_free(wz->acc);
        wz->acc = NULL;
        return;
    }
    accounts_add(wz->acc);
    if (!accounts_save(&err)) {
        error_dialog(GTK_WINDOW(as), _("Could not save the account"), err->message);
        g_clear_error(&err);
    }
    wz->applied = TRUE;
}

static void
on_close(GtkWidget *w, gpointer data)
{
    gtk_main_quit();
}

static gboolean
on_delete_event(GtkWidget *w, GdkEvent *ev, gpointer data)
{
    gtk_main_quit();
    return TRUE;   /* la ventana se destruye después de gtk_main() */
}

static GtkWidget *
page_with_intro(const char *text, GtkWidget *content, GtkWidget **label_out)
{
    GtkWidget *vb = gtk_vbox_new(FALSE, 6), *l = gtk_label_new(NULL);

    gtk_container_set_border_width(GTK_CONTAINER(vb), 6);
    gtk_label_set_markup(GTK_LABEL(l), text);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_misc_set_alignment(GTK_MISC(l), 0, 0);
    gtk_widget_set_size_request(l, 460, -1);
    gtk_box_pack_start(GTK_BOX(vb), l, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(vb), content, FALSE, FALSE, 0);
    if (label_out)
        *label_out = l;
    return vb;
}

Account *
account_wizard_run(GtkWindow *parent)
{
    Wizard       wz;
    GtkAssistant *as;
    GtkWidget    *p, *logo = NULL;
    GtkIconTheme *it = gtk_icon_theme_get_default();
    GdkPixbuf    *pix = gtk_icon_theme_load_icon(it, "pelicanmail-logo", 48, 0, NULL);
    Account      *defaults = account_new();

    memset(&wz, 0, sizeof wz);
    wz.assistant = gtk_assistant_new();
    as = GTK_ASSISTANT(wz.assistant);
    gtk_window_set_title(GTK_WINDOW(as), _("New Email Account"));
    gtk_window_set_transient_for(GTK_WINDOW(as), parent);
    gtk_window_set_modal(GTK_WINDOW(as), TRUE);
    gtk_window_set_position(GTK_WINDOW(as), GTK_WIN_POS_CENTER_ON_PARENT);
    gtk_window_set_default_size(GTK_WINDOW(as), 560, 440);
    (void) logo;

    /* 0. bienvenida */
    p = page_with_intro(
        _("<big><b>Let's set up your email</b></big>\n\nIn three steps: "
          "your details, the server to receive and the server to send. For "
          "the best-known providers PelicanMail fills in the servers by "
          "itself.\n\nYou will need your address and your password (or the "
          "“app password”, if your provider asks for one)."), gtk_vbox_new(FALSE, 0), NULL);
    wz.pages[PAGE_INTRO] = p;
    gtk_assistant_append_page(as, p);
    gtk_assistant_set_page_type(as, p, GTK_ASSISTANT_PAGE_INTRO);
    gtk_assistant_set_page_title(as, p, _("Welcome"));
    gtk_assistant_set_page_complete(as, p, TRUE);

    /* 1. identidad */
    p = page_with_intro(_("These details appear in the emails you send."),
                        build_identity(&wz.f, TRUE), NULL);
    wz.pages[PAGE_IDENTITY] = p;
    gtk_assistant_append_page(as, p);
    gtk_assistant_set_page_title(as, p, _("Your details"));

    /* 2. entrada */
    p = page_with_intro("", build_incoming(&wz.f, FALSE), &wz.f.provider_label);
    wz.pages[PAGE_INCOMING] = p;
    gtk_assistant_append_page(as, p);
    gtk_assistant_set_page_title(as, p, _("Receiving mail"));

    /* 3. salida */
    p = page_with_intro(_("The SMTP server is the one that sends your mail."),
                        build_outgoing(&wz.f), NULL);
    wz.pages[PAGE_OUTGOING] = p;
    gtk_assistant_append_page(as, p);
    gtk_assistant_set_page_title(as, p, _("Sending mail"));

    /* 4. resumen */
    wz.summary = gtk_label_new(NULL);
    gtk_label_set_line_wrap(GTK_LABEL(wz.summary), TRUE);
    gtk_misc_set_alignment(GTK_MISC(wz.summary), 0, 0);
    gtk_widget_set_size_request(wz.summary, 460, -1);
    p = gtk_vbox_new(FALSE, 0);
    gtk_container_set_border_width(GTK_CONTAINER(p), 12);
    gtk_box_pack_start(GTK_BOX(p), wz.summary, FALSE, FALSE, 0);
    wz.pages[PAGE_SUMMARY] = p;
    gtk_assistant_append_page(as, p);
    gtk_assistant_set_page_type(as, p, GTK_ASSISTANT_PAGE_CONFIRM);
    gtk_assistant_set_page_title(as, p, _("Done"));
    gtk_assistant_set_page_complete(as, p, TRUE);

    if (pix) {
        int i;
        for (i = 0; i < 5; i++)
            gtk_assistant_set_page_header_image(as, wz.pages[i], pix);
        g_object_unref(pix);
    }

    form_load(&wz.f, defaults);
    account_free(defaults);
    {
        const char *real = g_get_real_name();
        /* el nombre real del sistema, si lo hay (no «root» ni «Unknown») */
        if (real && *real && g_strcmp0(real, "Unknown") != 0 &&
            g_strcmp0(real, g_get_user_name()) != 0)
            gtk_entry_set_text(GTK_ENTRY(wz.f.fullname), real);
    }
    g_signal_connect(wz.f.email, "changed", G_CALLBACK(identity_changed), &wz);
    g_signal_connect(wz.f.fullname, "changed", G_CALLBACK(identity_changed), &wz);
    g_signal_connect(wz.f.in_server, "changed", G_CALLBACK(servers_changed), &wz);
    g_signal_connect(wz.f.in_user, "changed", G_CALLBACK(servers_changed), &wz);
    g_signal_connect(wz.f.smtp_server, "changed", G_CALLBACK(servers_changed), &wz);
    g_signal_connect(as, "prepare", G_CALLBACK(on_prepare), &wz);
    g_signal_connect(as, "apply", G_CALLBACK(on_apply), &wz);
    g_signal_connect(as, "cancel", G_CALLBACK(on_close), NULL);
    g_signal_connect(as, "close", G_CALLBACK(on_close), NULL);
    g_signal_connect(as, "delete-event", G_CALLBACK(on_delete_event), NULL);

    gtk_widget_show_all(wz.assistant);
    gtk_main();
    form_cleanup(&wz.f);
    gtk_widget_destroy(wz.assistant);
    g_free(wz.f.guessed_for);
    return wz.applied ? wz.acc : NULL;
}

/* ====================================================================
 * Editor de una cuenta
 * ==================================================================== */

gboolean
account_edit_run(GtkWindow *parent, Account *a)
{
    AccountForm f;
    GtkWidget  *dlg, *nb, *area;
    gboolean    saved = FALSE;
    char       *title;

    memset(&f, 0, sizeof f);
    title = g_strdup_printf(_("Account: %s"), a->name ? a->name : a->email);
    dlg = gtk_dialog_new_with_buttons(title, parent, GTK_DIALOG_MODAL,
                                      GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                      GTK_STOCK_SAVE, GTK_RESPONSE_ACCEPT, NULL);
    g_free(title);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    nb = gtk_notebook_new();
    gtk_container_set_border_width(GTK_CONTAINER(nb), 6);
    gtk_box_pack_start(GTK_BOX(area), nb, TRUE, TRUE, 0);

    /* la contraseña de entrada va en la pestaña Recepción */
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), build_identity(&f, FALSE),
                             gtk_label_new_with_mnemonic(_("_General")));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), build_incoming(&f, TRUE),
                             gtk_label_new_with_mnemonic(_("_Receiving")));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), build_outgoing(&f),
                             gtk_label_new_with_mnemonic(_("_Sending")));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), build_signature(&f),
                             gtk_label_new_with_mnemonic(_("Si_gnature")));

    form_load(&f, a);
    gtk_widget_show_all(dlg);
    update_sensitivity(NULL, &f);

    while (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *problem = form_validate(&f);
        Account    *tmp;
        GError     *err = NULL;

        if (problem) {
            error_dialog(GTK_WINDOW(dlg), problem, NULL);
            continue;
        }
        tmp = account_copy(a);
        form_store(&f, tmp);
        if (!confirm_insecure(GTK_WINDOW(dlg), tmp)) {
            account_free(tmp);
            continue;
        }
        form_store(&f, a);
        account_free(tmp);
        if (!accounts_save(&err)) {
            error_dialog(GTK_WINDOW(dlg), _("Could not save the account"), err->message);
            g_clear_error(&err);
        }
        saved = TRUE;
        break;
    }
    form_cleanup(&f);
    gtk_widget_destroy(dlg);
    return saved;
}

/* ====================================================================
 * Lista de cuentas
 * ==================================================================== */

enum { C_DEFAULT, C_NAME, C_EMAIL, C_TYPE, C_PTR, C_ENABLED, C_N };

typedef struct {
    GtkWidget           *dlg, *view, *edit_btn, *del_btn, *def_btn, *up_btn, *down_btn;
    GtkListStore        *store;
    AccountsChangedFunc  cb;
    gpointer             cb_data;
} AccountsDlg;

static void
refill(AccountsDlg *d, Account *select)
{
    GPtrArray  *arr = accounts_get();
    GtkTreeIter it;
    guint       i;

    gtk_list_store_clear(d->store);
    for (i = 0; i < arr->len; i++) {
        Account *a = arr->pdata[i];
        char    *type = g_strdup_printf("%s · %s", account_proto_name(a->in_proto),
                                        a->in_server);
        gtk_list_store_append(d->store, &it);
        gtk_list_store_set(d->store, &it,
                           C_DEFAULT, a->is_default ? "★" : NULL, C_ENABLED, a->enabled,
                           C_NAME, a->name, C_EMAIL, a->email, C_TYPE, type,
                           C_PTR, a, -1);
        if (a == select)
            gtk_tree_selection_select_iter(
                gtk_tree_view_get_selection(GTK_TREE_VIEW(d->view)), &it);
        g_free(type);
    }
    if (d->cb)
        d->cb(d->cb_data);
}

static Account *
selected(AccountsDlg *d)
{
    GtkTreeModel *m;
    GtkTreeIter   it;
    Account      *a = NULL;

    if (gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(d->view)), &m, &it))
        gtk_tree_model_get(m, &it, C_PTR, &a, -1);
    return a;
}

static void
update_buttons(GtkTreeSelection *s, AccountsDlg *d)
{
    Account *a = selected(d);
    gtk_widget_set_sensitive(d->edit_btn, a != NULL);
    gtk_widget_set_sensitive(d->del_btn, a != NULL);
    gtk_widget_set_sensitive(d->def_btn, a && !a->is_default);
    {
        GPtrArray *arr = accounts_get();
        gtk_widget_set_sensitive(d->up_btn, a && arr->len && arr->pdata[0] != a);
        gtk_widget_set_sensitive(d->down_btn, a && arr->len && arr->pdata[arr->len - 1] != a);
    }
}

static void
move_selected(AccountsDlg *d, int delta)
{
    Account *a = selected(d);
    if (a && accounts_move(a, delta)) {
        accounts_save(NULL);
        refill(d, a);
    }
}

static void on_up(GtkButton *b, AccountsDlg *d)   { move_selected(d, -1); }
static void on_down(GtkButton *b, AccountsDlg *d) { move_selected(d, +1); }

static void
on_add(GtkButton *b, AccountsDlg *d)
{
    Account *a = account_wizard_run(GTK_WINDOW(d->dlg));
    if (a)
        refill(d, a);
}

static void
on_edit(GtkButton *b, AccountsDlg *d)
{
    Account *a = selected(d);
    if (a && account_edit_run(GTK_WINDOW(d->dlg), a))
        refill(d, a);
}

static void
on_row_activated(GtkTreeView *tv, GtkTreePath *p, GtkTreeViewColumn *c, AccountsDlg *d)
{
    on_edit(NULL, d);
}

static void
on_delete(GtkButton *b, AccountsDlg *d)
{
    Account   *a = selected(d);
    GtkWidget *q;
    GError    *err = NULL;
    gint       r;

    if (!a)
        return;
    q = gtk_message_dialog_new(GTK_WINDOW(d->dlg), GTK_DIALOG_MODAL,
                               GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
                               _("Delete the account “%s”?"), a->name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(q),
        _("The settings and the saved password are deleted. The mail on "
          "the server is not touched."));
    gtk_dialog_add_buttons(GTK_DIALOG(q), GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                           GTK_STOCK_DELETE, GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(q), GTK_RESPONSE_CANCEL);
    r = gtk_dialog_run(GTK_DIALOG(q));
    gtk_widget_destroy(q);
    if (r != GTK_RESPONSE_ACCEPT)
        return;
    accounts_remove(a);
    if (!accounts_save(&err)) {
        error_dialog(GTK_WINDOW(d->dlg), _("Could not save"), err->message);
        g_clear_error(&err);
    }
    refill(d, NULL);
}

static void
on_default(GtkButton *b, AccountsDlg *d)
{
    Account *a = selected(d);
    GError  *err = NULL;

    if (!a)
        return;
    accounts_set_default(a);
    if (!accounts_save(&err)) {
        error_dialog(GTK_WINDOW(d->dlg), _("Could not save"), err->message);
        g_clear_error(&err);
    }
    refill(d, a);
}

static GtkWidget *
side_button(const char *stock, const char *label, GCallback cb, AccountsDlg *d)
{
    GtkWidget *b = gtk_button_new_with_mnemonic(label);
    gtk_button_set_image(GTK_BUTTON(b), gtk_image_new_from_stock(stock, GTK_ICON_SIZE_BUTTON));
    gtk_button_set_alignment(GTK_BUTTON(b), 0, 0.5);
    g_signal_connect(b, "clicked", cb, d);
    return b;
}

/* Habilitar o deshabilitar una cuenta: deshabilitada no se conecta */
static void
on_enabled_toggled(GtkCellRendererToggle *r, char *path, AccountsDlg *d)
{
    GtkTreeIter it;
    Account    *a;
    if (!gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(d->store), &it, path))
        return;
    gtk_tree_model_get(GTK_TREE_MODEL(d->store), &it, C_PTR, &a, -1);
    a->enabled = !a->enabled;
    accounts_save(NULL);
    refill(d, a);
}

void
accounts_dialog_run(GtkWindow *parent, AccountsChangedFunc cb, gpointer data)
{
    AccountsDlg        d;
    GtkWidget         *area, *hb, *sw, *vb;
    GtkCellRenderer   *r;
    GtkTreeViewColumn *col;

    memset(&d, 0, sizeof d);
    d.cb = cb;
    d.cb_data = data;
    d.dlg = gtk_dialog_new_with_buttons(_("Accounts"), parent, GTK_DIALOG_MODAL,
                                        GTK_STOCK_CLOSE, GTK_RESPONSE_CLOSE, NULL);
    gtk_window_set_default_size(GTK_WINDOW(d.dlg), 640, 320);
    area = gtk_dialog_get_content_area(GTK_DIALOG(d.dlg));

    hb = gtk_hbox_new(FALSE, 8);
    gtk_container_set_border_width(GTK_CONTAINER(hb), 8);
    gtk_box_pack_start(GTK_BOX(area), hb, TRUE, TRUE, 0);

    d.store = gtk_list_store_new(C_N, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                 G_TYPE_STRING, G_TYPE_POINTER, G_TYPE_BOOLEAN);
    d.view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(d.store));
    g_object_unref(d.store);
    gtk_tree_view_set_rules_hint(GTK_TREE_VIEW(d.view), TRUE);

    r = gtk_cell_renderer_toggle_new();
    col = gtk_tree_view_column_new_with_attributes(_("On"), r, "active", C_ENABLED, NULL);
    g_signal_connect(r, "toggled", G_CALLBACK(on_enabled_toggled), &d);
    gtk_tree_view_append_column(GTK_TREE_VIEW(d.view), col);
    gtk_widget_set_tooltip_text(d.view, NULL);
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "foreground", "#C89600", NULL);
    col = gtk_tree_view_column_new_with_attributes("", r, "text", C_DEFAULT, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(d.view), col);
    r = gtk_cell_renderer_text_new();
    col = gtk_tree_view_column_new_with_attributes(_("Account"), r, "text", C_NAME, NULL);
    gtk_tree_view_column_set_resizable(col, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(d.view), col);
    r = gtk_cell_renderer_text_new();
    col = gtk_tree_view_column_new_with_attributes(_("Email"), r, "text", C_EMAIL, NULL);
    gtk_tree_view_column_set_resizable(col, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(d.view), col);
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    col = gtk_tree_view_column_new_with_attributes(_("Server"), r, "text", C_TYPE, NULL);
    gtk_tree_view_column_set_expand(col, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(d.view), col);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), d.view);
    gtk_box_pack_start(GTK_BOX(hb), sw, TRUE, TRUE, 0);

    vb = gtk_vbox_new(FALSE, 6);
    gtk_box_pack_start(GTK_BOX(vb),
        side_button(GTK_STOCK_ADD, _("_Add…"), G_CALLBACK(on_add), &d), FALSE, FALSE, 0);
    d.edit_btn = side_button(GTK_STOCK_EDIT, _("_Edit…"), G_CALLBACK(on_edit), &d);
    gtk_box_pack_start(GTK_BOX(vb), d.edit_btn, FALSE, FALSE, 0);
    d.del_btn = side_button(GTK_STOCK_DELETE, _("_Delete"), G_CALLBACK(on_delete), &d);
    gtk_box_pack_start(GTK_BOX(vb), d.del_btn, FALSE, FALSE, 0);
    d.def_btn = side_button(GTK_STOCK_APPLY, _("De_fault"), G_CALLBACK(on_default), &d);
    gtk_widget_set_tooltip_text(d.def_btn, _("The account used to send if "
                                             "you don't choose another one"));
    gtk_box_pack_start(GTK_BOX(vb), d.def_btn, FALSE, FALSE, 0);
    /* el orden de la lista es el del árbol de carpetas */
    d.up_btn = side_button(GTK_STOCK_GO_UP, _("_Up"), G_CALLBACK(on_up), &d);
    gtk_widget_set_tooltip_text(d.up_btn, _("Move the account up in the folder tree"));
    gtk_box_pack_start(GTK_BOX(vb), d.up_btn, FALSE, FALSE, 0);
    d.down_btn = side_button(GTK_STOCK_GO_DOWN, _("Do_wn"), G_CALLBACK(on_down), &d);
    gtk_widget_set_tooltip_text(d.down_btn, _("Move the account down in the folder tree"));
    gtk_box_pack_start(GTK_BOX(vb), d.down_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), vb, FALSE, FALSE, 0);

    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(d.view)), "changed",
                     G_CALLBACK(update_buttons), &d);
    g_signal_connect(d.view, "row-activated", G_CALLBACK(on_row_activated), &d);

    {
        AccountsChangedFunc saved = d.cb;
        d.cb = NULL;                 /* no avisar en el llenado inicial */
        refill(&d, accounts_default());
        d.cb = saved;
    }
    update_buttons(NULL, &d);
    gtk_widget_show_all(d.dlg);
    gtk_dialog_run(GTK_DIALOG(d.dlg));
    gtk_widget_destroy(d.dlg);
}
