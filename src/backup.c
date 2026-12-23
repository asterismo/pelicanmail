/* backup.c - exportar e importar todo PelicanMail (ver backup.h)
 *
 * El respaldo es un .tar.gz con:
 *   LEEME.txt   qué es y cómo abrirlo a mano
 *   config/     ~/.config/pelicanmail (cuentas, preferencias, certificados
 *               aceptados y, si se pidió, las contraseñas)
 *   datos/      ~/.local/share/pelicanmail (libreta de direcciones y, si se
 *               pidió, la copia local de los mensajes IMAP)
 * Cifrado (obligatorio si lleva contraseñas) con GnuPG en modo simétrico
 * (AES-256, una frase): se abre con PelicanMail o con
 *   gpg -d respaldo.tar.gz.gpg | tar xz
 *
 * tar y gpg corren en un proceso aparte, sin pasar por la memoria de
 * PelicanMail (una caché de varios GB no entra en 4 GB de RAM). La frase
 * va por un descriptor (fd 3), nunca en la línea de comandos ni en el
 * entorno.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include "backup.h"
#include "i18n.h"

static char *
config_dir(void)
{
    return g_build_filename(g_get_user_config_dir(), "pelicanmail", NULL);
}

static char *
data_dir(void)
{
    return g_build_filename(g_get_user_data_dir(), "pelicanmail", NULL);
}

static char *
find_gpg(void)
{
    char *p = g_find_program_in_path("gpg");
    return p ? p : g_find_program_in_path("gpg2");
}

static void
remove_tree(const char *path)
{
    GDir       *d;
    const char *n;

    if (g_file_test(path, G_FILE_TEST_IS_SYMLINK) || !g_file_test(path, G_FILE_TEST_IS_DIR)) {
        g_remove(path);
        return;
    }
    if ((d = g_dir_open(path, 0, NULL))) {
        while ((n = g_dir_read_name(d))) {
            char *p = g_build_filename(path, n, NULL);
            remove_tree(p);
            g_free(p);
        }
        g_dir_close(d);
    }
    g_rmdir(path);
}

static void
error_dialog(GtkWindow *parent, const char *primary, const char *secondary)
{
    GtkWidget *m = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                          GTK_BUTTONS_CLOSE, "%s", primary);
    if (secondary && *secondary)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(m), "%s", secondary);
    gtk_dialog_run(GTK_DIALOG(m));
    gtk_widget_destroy(m);
}

/* ---------- proceso aparte con ventana de avance ---------- */

typedef struct {
    GtkWidget    *dlg, *bar, *label;
    GSubprocess  *proc;
    GCancellable *cancel;
    guint         timer;
    char         *watch;        /* archivo cuyo tamaño se muestra */
    gboolean      done, ok, cancelled;
    char         *errout;
    GMainLoop    *loop;
} Run;

static void
child_setup(gpointer data)
{
    setpgid(0, 0);   /* grupo propio: Cancelar corta tar y gpg juntos */
}

static gboolean
run_tick(gpointer data)
{
    Run       *r = data;
    GStatBuf   st;

    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(r->bar));
    if (r->watch && g_stat(r->watch, &st) == 0) {
        char *sz = g_format_size(st.st_size);
        char *t = g_strdup_printf(_("%s written"), sz);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(r->bar), t);
        g_free(t);
        g_free(sz);
    }
    return G_SOURCE_CONTINUE;
}

static void
run_done(GObject *src, GAsyncResult *res, gpointer data)
{
    Run   *r = data;
    char  *err = NULL;
    GError *e = NULL;

    if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, NULL, &err, &e))
        r->ok = g_subprocess_get_if_exited(r->proc) && g_subprocess_get_exit_status(r->proc) == 0;
    else
        r->errout = g_strdup(e ? e->message : "?");
    if (!r->errout)
        r->errout = err;
    else
        g_free(err);
    g_clear_error(&e);
    r->done = TRUE;
    g_main_loop_quit(r->loop);
}

static void
on_run_cancel(GtkWidget *b, gint resp, Run *r)
{
    if (r->done)
        return;
    r->cancelled = TRUE;
    {
        const char *id = g_subprocess_get_identifier(r->proc);
        if (id)
            kill(-(pid_t) atoi(id), SIGTERM);
    }
}

/* Corre «bash -c script bash args…» con la frase (si hay) en el fd 3.
 * Devuelve TRUE si terminó bien; si no, *errout con lo que dijo. */
static gboolean
run_with_progress(GtkWindow *parent, const char *title, const char *what, const char *script,
                  const char *const *args, const char *pass, const char *watch,
                  char **errout, gboolean *cancelled)
{
    Run                  r = { 0 };
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE |
                                                       G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
    GPtrArray           *argv = g_ptr_array_new();
    GError              *e = NULL;
    GtkWidget           *box;
    int                  fds[2] = { -1, -1 };
    guint                i;

    if (pass) {
        if (pipe(fds) != 0) {
            *errout = g_strdup(g_strerror(errno));
            g_object_unref(l);
            g_ptr_array_free(argv, TRUE);
            return FALSE;
        }
        /* la frase entra entera en el búfer del caño (64 KiB) */
        if (write(fds[1], pass, strlen(pass)) < 0 || write(fds[1], "\n", 1) < 0) {
            /* si no se pudo, gpg falla y se avisa como frase incorrecta */
        }
        close(fds[1]);
        g_subprocess_launcher_take_fd(l, fds[0], 3);
    }
    g_subprocess_launcher_set_child_setup(l, child_setup, NULL, NULL);
    g_ptr_array_add(argv, (gpointer) "bash");
    g_ptr_array_add(argv, (gpointer) "-c");
    g_ptr_array_add(argv, (gpointer) script);
    g_ptr_array_add(argv, (gpointer) "bash");
    for (i = 0; args[i]; i++)
        g_ptr_array_add(argv, (gpointer) args[i]);
    g_ptr_array_add(argv, NULL);
    r.proc = g_subprocess_launcher_spawnv(l, (const char *const *) argv->pdata, &e);
    g_ptr_array_free(argv, TRUE);
    g_object_unref(l);
    if (!r.proc) {
        *errout = g_strdup(e->message);
        g_error_free(e);
        return FALSE;
    }

    r.dlg = gtk_dialog_new_with_buttons(title, parent, GTK_DIALOG_MODAL,
                                        GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL, NULL);
    gtk_window_set_deletable(GTK_WINDOW(r.dlg), FALSE);
    box = gtk_vbox_new(FALSE, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    r.label = gtk_label_new(what);
    gtk_misc_set_alignment(GTK_MISC(r.label), 0, 0.5);
    gtk_box_pack_start(GTK_BOX(box), r.label, FALSE, FALSE, 0);
    r.bar = gtk_progress_bar_new();
    gtk_widget_set_size_request(r.bar, 360, -1);
    gtk_box_pack_start(GTK_BOX(box), r.bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(r.dlg))), box, TRUE, TRUE, 0);
    g_signal_connect(r.dlg, "response", G_CALLBACK(on_run_cancel), &r);
    gtk_widget_show_all(r.dlg);

    r.watch = (char *) watch;
    r.loop = g_main_loop_new(NULL, FALSE);
    r.timer = g_timeout_add(300, run_tick, &r);
    g_subprocess_communicate_utf8_async(r.proc, NULL, NULL, run_done, &r);
    g_main_loop_run(r.loop);   /* la interfaz sigue viva; el diálogo es modal */
    g_source_remove(r.timer);
    g_main_loop_unref(r.loop);
    gtk_widget_destroy(r.dlg);
    g_object_unref(r.proc);
    *cancelled = r.cancelled;
    *errout = r.errout;
    return r.ok && !r.cancelled;
}

/* ---------- la frase ---------- */

static GtkWidget *
pass_entry(void)
{
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(e), FALSE);
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    return e;
}

/* ---------- tamaño de lo que se va a guardar ---------- */

typedef struct {
    guint64 msgs, rest;
} Sizes;

static void
add_size(const char *path, guint64 *acc)
{
    GDir       *d = g_dir_open(path, 0, NULL);
    const char *n;
    if (!d)
        return;
    while ((n = g_dir_read_name(d))) {
        char    *p = g_build_filename(path, n, NULL);
        GStatBuf st;
        if (g_lstat(p, &st) == 0) {
            if (S_ISDIR(st.st_mode))
                add_size(p, acc);
            else
                *acc += st.st_size;
        }
        g_free(p);
    }
    g_dir_close(d);
}

static void
sizes_thread(GTask *t, gpointer src, gpointer data, GCancellable *c)
{
    Sizes      *s = g_new0(Sizes, 1);
    char       *cd = config_dir(), *dd = data_dir();
    GDir       *d;
    const char *n;

    add_size(cd, &s->rest);
    if ((d = g_dir_open(dd, 0, NULL))) {
        while ((n = g_dir_read_name(d))) {
            char *p = g_build_filename(dd, n, NULL);
            if (g_str_has_prefix(n, "cuenta-") && g_file_test(p, G_FILE_TEST_IS_DIR))
                add_size(p, &s->msgs);
            else {
                GStatBuf st;
                if (g_stat(p, &st) == 0)
                    s->rest += st.st_size;
            }
            g_free(p);
        }
        g_dir_close(d);
    }
    g_free(cd);
    g_free(dd);
    g_task_return_pointer(t, s, g_free);
}

typedef struct {
    GtkWidget *dlg, *msgs, *nopass, *withpass, *encrypt, *pass1, *pass2, *passbox, *size;
    gboolean   have_gpg;
} ExportUI;

static void
sizes_done(GObject *src, GAsyncResult *res, gpointer data)
{
    GtkWidget *msgs = data;
    Sizes     *s = g_task_propagate_pointer(G_TASK(res), NULL);

    if (s && g_object_get_data(G_OBJECT(msgs), "vivo")) {
        char *a = g_format_size(s->msgs);
        char *t = g_strdup_printf(_("Include the local copy of the messages (%s)"), a);
        gtk_button_set_label(GTK_BUTTON(msgs), t);
        g_free(t);
        g_free(a);
    }
    g_free(s);
    g_object_unref(msgs);
}

static void
export_sync_ui(GtkWidget *w, ExportUI *u)
{
    gboolean withpass = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(u->withpass));

    if (withpass)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->encrypt), TRUE);
    gtk_widget_set_sensitive(u->encrypt, u->have_gpg && !withpass);
    gtk_widget_set_sensitive(u->passbox, u->have_gpg &&
                             gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(u->encrypt)));
}

static void
on_msgs_destroy(GtkWidget *w, gpointer data)
{
    g_object_set_data(G_OBJECT(w), "vivo", NULL);
}

void
backup_export(GtkWindow *parent)
{
    ExportUI    u = { 0 };
    GtkWidget  *box, *lbl, *tbl, *note;
    char       *gpg = find_gpg();
    GTask      *task;
    gboolean    msgs, withpass, enc;
    char       *pass = NULL, *out = NULL;

    u.have_gpg = gpg != NULL;
    u.dlg = gtk_dialog_new_with_buttons(_("Export Everything"), parent,
                                        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                        GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                        _("_Export…"), GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(u.dlg), GTK_RESPONSE_OK);
    box = gtk_vbox_new(FALSE, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(u.dlg))), box, TRUE, TRUE, 0);

    lbl = gtk_label_new(_("Saves everything PelicanMail keeps in one file: accounts, "
                          "preferences, accepted certificates, the address book and the local "
                          "copy of the messages. On the new computer, open it with "
                          "File → Import…"));
    gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
    gtk_widget_set_size_request(lbl, 440, -1);
    gtk_misc_set_alignment(GTK_MISC(lbl), 0, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);

    u.msgs = gtk_check_button_new_with_label(_("Include the local copy of the messages (calculating…)"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u.msgs), TRUE);
    gtk_widget_set_tooltip_text(u.msgs, _("Without it the new computer downloads the messages "
                                          "from the server again"));
    g_object_set_data(G_OBJECT(u.msgs), "vivo", GINT_TO_POINTER(1));
    g_signal_connect(u.msgs, "destroy", G_CALLBACK(on_msgs_destroy), NULL);
    gtk_box_pack_start(GTK_BOX(box), u.msgs, FALSE, FALSE, 0);

    u.nopass = gtk_radio_button_new_with_label(NULL, _("Without passwords: the new computer "
                                                       "asks for them when connecting"));
    u.withpass = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(u.nopass),
                                                             _("With the passwords (the file is "
                                                               "always encrypted)"));
    gtk_box_pack_start(GTK_BOX(box), u.nopass, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), u.withpass, FALSE, FALSE, 0);
    gtk_widget_set_sensitive(u.withpass, u.have_gpg);

    u.encrypt = gtk_check_button_new_with_label(_("Encrypt the backup with a passphrase"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u.encrypt), u.have_gpg);
    gtk_box_pack_start(GTK_BOX(box), u.encrypt, FALSE, FALSE, 0);

    u.passbox = gtk_alignment_new(0, 0, 1, 1);
    gtk_alignment_set_padding(GTK_ALIGNMENT(u.passbox), 0, 0, 24, 0);
    tbl = gtk_table_new(2, 2, FALSE);
    gtk_table_set_row_spacings(GTK_TABLE(tbl), 4);
    gtk_table_set_col_spacings(GTK_TABLE(tbl), 8);
    u.pass1 = pass_entry();
    u.pass2 = pass_entry();
    lbl = gtk_label_new_with_mnemonic(_("_Passphrase:"));
    gtk_misc_set_alignment(GTK_MISC(lbl), 0, 0.5);
    gtk_label_set_mnemonic_widget(GTK_LABEL(lbl), u.pass1);
    gtk_table_attach(GTK_TABLE(tbl), lbl, 0, 1, 0, 1, GTK_FILL, 0, 0, 0);
    gtk_table_attach_defaults(GTK_TABLE(tbl), u.pass1, 1, 2, 0, 1);
    lbl = gtk_label_new_with_mnemonic(_("_Repeat:"));
    gtk_misc_set_alignment(GTK_MISC(lbl), 0, 0.5);
    gtk_label_set_mnemonic_widget(GTK_LABEL(lbl), u.pass2);
    gtk_table_attach(GTK_TABLE(tbl), lbl, 0, 1, 1, 2, GTK_FILL, 0, 0, 0);
    gtk_table_attach_defaults(GTK_TABLE(tbl), u.pass2, 1, 2, 1, 2);
    gtk_container_add(GTK_CONTAINER(u.passbox), tbl);
    gtk_box_pack_start(GTK_BOX(box), u.passbox, FALSE, FALSE, 0);

    note = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(note), u.have_gpg
        ? _("<small>Encrypted with GnuPG (AES-256). Without the passphrase it cannot be "
            "opened: there is no way to recover it. By hand: "
            "<tt>gpg -d FILE | tar xz</tt></small>")
        : _("<small>GnuPG is not installed: the backup cannot be encrypted, so it does not "
            "include the passwords.</small>"));
    gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_set_size_request(note, 440, -1);
    gtk_misc_set_alignment(GTK_MISC(note), 0, 0);
    gtk_box_pack_start(GTK_BOX(box), note, FALSE, FALSE, 0);

    g_signal_connect(u.withpass, "toggled", G_CALLBACK(export_sync_ui), &u);
    g_signal_connect(u.encrypt, "toggled", G_CALLBACK(export_sync_ui), &u);
    export_sync_ui(NULL, &u);
    gtk_widget_show_all(u.dlg);

    task = g_task_new(NULL, NULL, sizes_done, g_object_ref(u.msgs));
    g_task_run_in_thread(task, sizes_thread);
    g_object_unref(task);

    for (;;) {
        if (gtk_dialog_run(GTK_DIALOG(u.dlg)) != GTK_RESPONSE_OK) {
            gtk_widget_destroy(u.dlg);
            g_free(gpg);
            return;
        }
        msgs = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(u.msgs));
        withpass = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(u.withpass));
        enc = u.have_gpg && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(u.encrypt));
        if (enc) {
            const char *a = gtk_entry_get_text(GTK_ENTRY(u.pass1));
            const char *b = gtk_entry_get_text(GTK_ENTRY(u.pass2));
            if (strcmp(a, b)) {
                error_dialog(GTK_WINDOW(u.dlg), _("The passphrases are not the same"), NULL);
                continue;
            }
            if (g_utf8_strlen(a, -1) < 8) {
                error_dialog(GTK_WINDOW(u.dlg), _("The passphrase is too short"),
                             _("Use at least 8 characters; several words are better."));
                continue;
            }
            pass = g_strdup(a);
        }
        break;
    }
    gtk_widget_destroy(u.dlg);

    /* dónde */
    {
        GtkWidget *fc = gtk_file_chooser_dialog_new(_("Save the Backup"), parent,
                                                    GTK_FILE_CHOOSER_ACTION_SAVE,
                                                    GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                                    GTK_STOCK_SAVE, GTK_RESPONSE_ACCEPT, NULL);
        GDateTime *now = g_date_time_new_now_local();
        char      *name = g_date_time_format(now, enc ? "pelicanmail-respaldo-%Y%m%d.tar.gz.gpg"
                                                      : "pelicanmail-respaldo-%Y%m%d.tar.gz");
        g_date_time_unref(now);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(fc), TRUE);
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), g_get_home_dir());
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(fc), name);
        g_free(name);
        if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT)
            out = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        gtk_widget_destroy(fc);
    }

    if (out) {
        /* carpeta temporal con dos enlaces: así el archivo queda con
         * config/ y datos/ sin importar dónde estén en esta PC */
        char       *tmpl = g_build_filename(g_get_tmp_dir(), "pelicanmail-exportar-XXXXXX", NULL);
        char       *st = g_mkdtemp_full(tmpl, 0700);
        char       *cd = config_dir(), *dd = data_dir();
        char       *lc = g_build_filename(st, "config", NULL), *ld = g_build_filename(st, "datos", NULL);
        char       *readme = g_build_filename(st, "LEEME.txt", NULL);
        char       *partial = g_strconcat(out, ".parcial", NULL);
        char       *errout = NULL;
        gboolean    ok, cancelled = FALSE;
        GPtrArray  *args = g_ptr_array_new();
        GDateTime  *now = g_date_time_new_now_local();
        char       *when = g_date_time_format(now, "%Y-%m-%d %H:%M");
        char       *txt = g_strdup_printf(
            "Respaldo de PelicanMail (%s)\n\n"
            "config/  va en ~/.config/pelicanmail\n"
            "datos/   va en ~/.local/share/pelicanmail\n\n"
            "Contraseñas: %s. Copia de los mensajes: %s.\n\n"
            "Se restaura con PelicanMail: Archivo → Importar…\n"
            "A mano: %s\n",
            when, withpass ? "sí" : "no", msgs ? "sí" : "no",
            enc ? "gpg -d ARCHIVO | tar xz" : "tar xzf ARCHIVO");
        static const char script[] =
            "S=\"$1\"; OUT=\"$2\"; ENC=\"$3\"; GPG=\"$4\"; shift 4\n"
            "if [ \"$ENC\" = 1 ]; then\n"
            "  tar -C \"$S\" -chzf - \"$@\" LEEME.txt config datos |\n"
            "    \"$GPG\" --batch --yes --quiet --pinentry-mode loopback --passphrase-fd 3 \\\n"
            "      --symmetric --cipher-algo AES256 -o \"$OUT\"\n"
            "  ps=(\"${PIPESTATUS[@]}\"); t=${ps[0]}; g=${ps[1]}\n"
            "else\n"
            "  tar -C \"$S\" -chzf \"$OUT\" \"$@\" LEEME.txt config datos; t=$?; g=0\n"
            "fi\n"
            /* tar sale con 1 si un archivo cambió mientras lo leía (la
             * sincronización sigue andando): el respaldo igual sirve */
            "[ \"$g\" -eq 0 ] && [ \"$t\" -le 1 ]\n";

        g_date_time_unref(now);
        g_mkdir_with_parents(dd, 0700);
        if (symlink(cd, lc) != 0 || symlink(dd, ld) != 0 ||
            !g_file_set_contents(readme, txt, -1, NULL)) {
            errout = g_strdup(g_strerror(errno));
            ok = FALSE;
        } else {
            g_ptr_array_add(args, st);
            g_ptr_array_add(args, partial);
            g_ptr_array_add(args, (gpointer) (enc ? "1" : "0"));
            g_ptr_array_add(args, gpg ? gpg : (gpointer) "gpg");
            if (!withpass)
                g_ptr_array_add(args, (gpointer) "--exclude=config/passwords");
            if (!msgs)
                g_ptr_array_add(args, (gpointer) "--exclude=datos/cuenta-*");
            g_ptr_array_add(args, (gpointer) "--exclude=config/*.lock");
            g_ptr_array_add(args, NULL);
            ok = run_with_progress(parent, _("Export Everything"), _("Saving the backup…"),
                                   script, (const char *const *) args->pdata,
                                   enc ? pass : NULL, partial, &errout, &cancelled);
            if (ok && g_rename(partial, out) != 0) {
                ok = FALSE;
                errout = g_strdup(g_strerror(errno));
            }
        }
        g_ptr_array_free(args, TRUE);
        if (!ok)
            g_remove(partial);
        g_chmod(out, 0600);
        remove_tree(st);   /* solo los enlaces y LEEME.txt: remove_tree no sigue enlaces */
        if (ok) {
            GStatBuf   sb;
            char      *sz = g_stat(out, &sb) == 0 ? g_format_size(sb.st_size) : g_strdup("?");
            GtkWidget *m = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
                                                  GTK_BUTTONS_CLOSE, _("Backup saved (%s)"), sz);
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(m), "%s\n\n%s", out,
                enc ? _("Keep the passphrase: without it the backup cannot be opened.")
                    : _("The file is not encrypted: it has your messages, keep it in a safe place."));
            gtk_dialog_run(GTK_DIALOG(m));
            gtk_widget_destroy(m);
            g_free(sz);
        } else if (!cancelled) {
            error_dialog(parent, _("Could not save the backup"), errout);
        }
        g_free(errout); g_free(txt); g_free(when); g_free(partial); g_free(readme);
        g_free(lc); g_free(ld); g_free(cd); g_free(dd); g_free(st);
    }
    if (pass) {
        memset(pass, 0, strlen(pass));
        g_free(pass);
    }
    g_free(out);
    g_free(gpg);
}

/* ---------- importar ---------- */

static char *pending;   /* carpeta con config/ y datos/ listos para ponerse */

static gboolean
is_gzip(const char *path)
{
    FILE   *f = g_fopen(path, "rb");
    guchar  b[2] = { 0, 0 };
    gboolean r;
    if (!f)
        return FALSE;
    r = fread(b, 1, 2, f) == 2 && b[0] == 0x1f && b[1] == 0x8b;
    fclose(f);
    return r;
}

static char *
ask_pass(GtkWindow *parent, const char *file)
{
    GtkWidget *dlg = gtk_dialog_new_with_buttons(_("Encrypted Backup"), parent,
                                                 GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                 GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                                 GTK_STOCK_OK, GTK_RESPONSE_OK, NULL);
    GtkWidget *box = gtk_vbox_new(FALSE, 6), *e = pass_entry();
    char      *t = g_strdup_printf(_("Passphrase of %s:"), file);
    GtkWidget *lbl = gtk_label_new(t);
    char      *out = NULL;

    g_free(t);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_misc_set_alignment(GTK_MISC(lbl), 0, 0.5);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK)
        out = g_strdup(gtk_entry_get_text(GTK_ENTRY(e)));
    gtk_widget_destroy(dlg);
    return out;
}

/* Nombres de las cuentas del respaldo, para mostrarlos */
static char *
backup_accounts(const char *staging, guint *n)
{
    char     *f = g_build_filename(staging, "config", "accounts.conf", NULL);
    GKeyFile *kf = g_key_file_new();
    GString  *g = g_string_new(NULL);
    char    **groups;
    int       i;

    *n = 0;
    if (g_key_file_load_from_file(kf, f, G_KEY_FILE_NONE, NULL)) {
        groups = g_key_file_get_groups(kf, NULL);
        for (i = 0; groups[i]; i++) {
            char *name = g_key_file_get_string(kf, groups[i], "nombre", NULL);
            char *mail = g_key_file_get_string(kf, groups[i], "correo", NULL);
            if (!name && !mail)
                continue;
            g_string_append_printf(g, "  • %s%s%s%s\n", name ? name : "", name && mail ? " <" : "",
                                   mail ? mail : "", name && mail ? ">" : "");
            (*n)++;
            g_free(name);
            g_free(mail);
        }
        g_strfreev(groups);
    }
    g_key_file_free(kf);
    g_free(f);
    return g_string_free(g, FALSE);
}

void
backup_import(GtkWindow *parent, void (*quit)(gpointer), gpointer data)
{
    GtkWidget *fc = gtk_file_chooser_dialog_new(_("Import a Backup"), parent,
                                                GTK_FILE_CHOOSER_ACTION_OPEN,
                                                GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                                GTK_STOCK_OPEN, GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter *ff = gtk_file_filter_new();
    char          *in = NULL, *pass = NULL, *gpg = NULL, *base, *dd, *tmpl, *st = NULL;
    char          *errout = NULL, *list, *chk;
    gboolean       enc, ok, cancelled = FALSE;
    guint          n;

    gtk_file_filter_set_name(ff, _("PelicanMail backups"));
    gtk_file_filter_add_pattern(ff, "*.tar.gz");
    gtk_file_filter_add_pattern(ff, "*.tar.gz.gpg");
    gtk_file_filter_add_pattern(ff, "*.tgz");
    gtk_file_filter_add_pattern(ff, "*.gpg");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), ff);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), g_get_home_dir());
    if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT)
        in = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
    gtk_widget_destroy(fc);
    if (!in)
        return;

    base = g_path_get_basename(in);
    enc = !is_gzip(in);
    if (enc) {
        if (!(gpg = find_gpg())) {
            error_dialog(parent, _("The backup is encrypted, but GnuPG is not installed"),
                         _("Install gnupg2 and try again."));
            goto out;
        }
        if (!(pass = ask_pass(parent, base)))
            goto out;
    }

    /* se abre aparte, al lado de los datos (mismo disco: después basta
     * con renombrar) */
    dd = g_build_filename(g_get_user_data_dir(), NULL);
    g_mkdir_with_parents(dd, 0700);
    tmpl = g_build_filename(dd, "pelicanmail-importar-XXXXXX", NULL);
    st = g_mkdtemp_full(tmpl, 0700);
    g_free(dd);
    if (!st) {
        error_dialog(parent, _("Could not import the backup"), g_strerror(errno));
        g_free(tmpl);
        goto out;
    }
    {
        static const char script[] =
            "IN=\"$1\"; S=\"$2\"; ENC=\"$3\"; GPG=\"$4\"\n"
            "if [ \"$ENC\" = 1 ]; then\n"
            "  \"$GPG\" --batch --quiet --pinentry-mode loopback --passphrase-fd 3 -d \"$IN\" |\n"
            "    tar -C \"$S\" -xzf - --no-same-owner\n"
            "  ps=(\"${PIPESTATUS[@]}\"); g=${ps[0]}; t=${ps[1]}\n"
            "else\n"
            "  tar -C \"$S\" -xzf \"$IN\" --no-same-owner; t=$?; g=0\n"
            "fi\n"
            "[ \"$g\" -eq 0 ] && [ \"$t\" -eq 0 ]\n";
        const char *args[] = { in, st, enc ? "1" : "0", gpg ? gpg : "gpg", NULL };
        ok = run_with_progress(parent, _("Import a Backup"), _("Opening the backup…"), script,
                               args, pass, NULL, &errout, &cancelled);
    }
    chk = g_build_filename(st, "config", NULL);
    if (ok && !g_file_test(chk, G_FILE_TEST_IS_DIR)) {
        ok = FALSE;
        g_free(errout);
        errout = g_strdup(_("The file is not a PelicanMail backup."));
    }
    g_free(chk);
    if (!ok) {
        if (!cancelled)
            error_dialog(parent, _("Could not import the backup"),
                         enc ? _("Wrong passphrase, or the file is damaged.") : errout);
        remove_tree(st);
        goto out;
    }

    list = backup_accounts(st, &n);
    {
        GtkWidget *m = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                              GTK_BUTTONS_NONE,
                                              ngettext("Import %u account?", "Import %u accounts?", n), n);
        char *cd = config_dir();
        char *acc = g_build_filename(cd, "accounts.conf", NULL);
        if (g_file_test(acc, G_FILE_TEST_EXISTS))
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(m),
                _("%s\nThey replace the accounts, preferences and messages of this computer. "
                  "What is here now is kept aside, next to %s, with «.antes-» and the date in "
                  "the name.\n\nPelicanMail restarts to use them."), list, cd);
        else
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(m),
                _("%s\nPelicanMail restarts to use them."), list);
        g_free(acc);
        gtk_dialog_add_buttons(GTK_DIALOG(m), GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                               _("_Import and Restart"), GTK_RESPONSE_OK, NULL);
        gtk_dialog_set_default_response(GTK_DIALOG(m), GTK_RESPONSE_OK);
        if (gtk_dialog_run(GTK_DIALOG(m)) == GTK_RESPONSE_OK) {
            pending = g_strdup(st);
            gtk_widget_destroy(m);
            g_free(cd);
            g_free(list);
            quit(data);
            goto out;
        }
        gtk_widget_destroy(m);
        g_free(cd);
    }
    g_free(list);
    remove_tree(st);
out:
    if (pass) {
        memset(pass, 0, strlen(pass));
        g_free(pass);
    }
    g_free(errout);
    g_free(st);
    g_free(gpg);
    g_free(base);
    g_free(in);
}

/* rename, o mv si están en discos distintos */
static gboolean
move_dir(const char *from, const char *to)
{
    char *dir = g_path_get_dirname(to);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    if (g_rename(from, to) == 0)
        return TRUE;
    {
        const char *argv[] = { "mv", from, to, NULL };
        gint        status = 1;
        g_spawn_sync(NULL, (char **) argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL,
                     &status, NULL);
        return status == 0;
    }
}

gboolean
backup_finish(void)
{
    GDateTime *now;
    char      *stamp;
    const char *what[2] = { "config", "datos" };
    char      *dest[2];
    int        i;

    if (!pending)
        return FALSE;
    now = g_date_time_new_now_local();
    stamp = g_date_time_format(now, "%Y%m%d-%H%M%S");
    g_date_time_unref(now);
    dest[0] = config_dir();
    dest[1] = data_dir();
    for (i = 0; i < 2; i++) {
        char *src = g_build_filename(pending, what[i], NULL);
        if (g_file_test(src, G_FILE_TEST_IS_DIR)) {
            if (g_file_test(dest[i], G_FILE_TEST_EXISTS)) {
                char *aside = g_strdup_printf("%s.antes-%s", dest[i], stamp);
                move_dir(dest[i], aside);
                g_free(aside);
            }
            if (!move_dir(src, dest[i]))
                g_printerr("PelicanMail: no se pudo poner %s en %s\n", src, dest[i]);
        }
        g_free(src);
    }
    {
        char *pw = g_build_filename(dest[0], "passwords", NULL);
        g_chmod(pw, 0600);
        g_free(pw);
        g_chmod(dest[0], 0700);
    }
    remove_tree(pending);   /* queda LEEME.txt */
    g_free(dest[0]);
    g_free(dest[1]);
    g_free(stamp);
    g_clear_pointer(&pending, g_free);
    return TRUE;
}
