/* logwin.c - ventana del registro de conexiones (Ver → Registro de conexiones)
 *
 * Muestra en vivo lo que netlog guarda: los comandos IMAP y SMTP que se
 * mandan, las respuestas de los servidores y los errores, para averiguar
 * por qué una cuenta no conecta. Una sola ventana; si ya está abierta se
 * trae al frente.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <gtk/gtk.h>
#include "logwin.h"
#include "netlog.h"
#include "i18n.h"

#define MAX_SHOWN 5000

typedef struct {
    GtkWidget     *window, *view, *follow, *errors_only;
    GtkTextBuffer *buf;
    guint64        last_seq;
    guint          listener;
} LogWin;

static LogWin *the_win;

static void
add_line(const NetLogLine *l, gpointer data)
{
    LogWin      *lw = data;
    GtkTextIter  end;
    GDateTime   *dt;
    char        *hora;
    const char  *arrow, *tag;

    lw->last_seq = l->seq;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(lw->errors_only)) &&
        l->kind != NETLOG_ERROR)
        return;
    switch (l->kind) {
    case NETLOG_SEND:  arrow = "→"; tag = "envio";  break;
    case NETLOG_RECV:  arrow = "←"; tag = NULL;     break;
    case NETLOG_ERROR: arrow = "✖"; tag = "error";  break;
    default:           arrow = "·"; tag = "info";   break;
    }
    dt = g_date_time_new_from_unix_local(l->time / G_USEC_PER_SEC);
    hora = dt ? g_date_time_format(dt, "%H:%M:%S") : g_strdup("--:--:--");
    if (dt)
        g_date_time_unref(dt);

    gtk_text_buffer_get_end_iter(lw->buf, &end);
    gtk_text_buffer_insert_with_tags_by_name(lw->buf, &end, hora, -1, "gris", NULL);
    gtk_text_buffer_insert(lw->buf, &end, "  ", -1);
    {
        /* 14 columnas: printf cuenta bytes, no letras (ñ, í…) */
        GString *who = g_string_new(NULL);
        const char *p = l->who;
        glong n = 0;
        for (; *p && n < 14; p = g_utf8_next_char(p), n++)
            g_string_append_unichar(who, g_utf8_get_char(p));
        for (; n < 14; n++)
            g_string_append_c(who, ' ');
        gtk_text_buffer_insert_with_tags_by_name(lw->buf, &end, who->str, -1, "quien", NULL);
        g_string_free(who, TRUE);
    }
    gtk_text_buffer_insert(lw->buf, &end, " ", -1);
    {
        char *p = g_strdup_printf("%-4s %s ", l->proto, arrow);
        gtk_text_buffer_insert_with_tags_by_name(lw->buf, &end, p, -1, "gris", NULL);
        g_free(p);
    }
    if (tag)
        gtk_text_buffer_insert_with_tags_by_name(lw->buf, &end, l->text, -1, tag, NULL);
    else
        gtk_text_buffer_insert(lw->buf, &end, l->text, -1);
    gtk_text_buffer_insert(lw->buf, &end, "\n", -1);
    g_free(hora);
}

static void
trim_and_scroll(LogWin *lw)
{
    gint n = gtk_text_buffer_get_line_count(lw->buf);
    if (n > MAX_SHOWN + 500) {   /* de a bloques: borrar línea por línea es lento */
        GtkTextIter a, b;
        gtk_text_buffer_get_start_iter(lw->buf, &a);
        gtk_text_buffer_get_iter_at_line(lw->buf, &b, n - MAX_SHOWN);
        gtk_text_buffer_delete(lw->buf, &a, &b);
    }
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(lw->follow))) {
        GtkTextIter end;
        GtkTextMark *m;
        gtk_text_buffer_get_end_iter(lw->buf, &end);
        m = gtk_text_buffer_create_mark(lw->buf, NULL, &end, FALSE);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(lw->view), m);
        gtk_text_buffer_delete_mark(lw->buf, m);
    }
}

static void
on_new_lines(gpointer data)
{
    LogWin *lw = data;
    netlog_foreach(lw->last_seq, add_line, lw);
    trim_and_scroll(lw);
}

static void
reload(LogWin *lw)
{
    gtk_text_buffer_set_text(lw->buf, "", -1);
    lw->last_seq = 0;
    on_new_lines(lw);
}

static void
on_clear(GtkWidget *b, LogWin *lw)
{
    netlog_clear();
    reload(lw);
}

static void
on_errors_only(GtkWidget *b, LogWin *lw)
{
    reload(lw);
}

static void
on_save(GtkWidget *b, LogWin *lw)
{
    GtkWidget *dlg = gtk_file_chooser_dialog_new(_("Save the Connection Log"),
                                                 GTK_WINDOW(lw->window),
                                                 GTK_FILE_CHOOSER_ACTION_SAVE,
                                                 GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                                                 GTK_STOCK_SAVE, GTK_RESPONSE_ACCEPT, NULL);
    GDateTime *now = g_date_time_new_now_local();
    char      *name = g_date_time_format(now, "pelicanmail-registro-%Y%m%d-%H%M.txt");

    g_date_time_unref(now);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), g_get_home_dir());
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), name);
    g_free(name);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char        *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        GtkTextIter  a, z;
        char        *text;
        GError      *err = NULL;
        gtk_text_buffer_get_bounds(lw->buf, &a, &z);
        text = gtk_text_buffer_get_text(lw->buf, &a, &z, FALSE);
        if (!g_file_set_contents(path, text, -1, &err)) {
            GtkWidget *m = gtk_message_dialog_new(GTK_WINDOW(dlg), GTK_DIALOG_MODAL,
                                                  GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                                  "%s", err->message);
            gtk_dialog_run(GTK_DIALOG(m));
            gtk_widget_destroy(m);
            g_error_free(err);
        }
        g_free(text);
        g_free(path);
    }
    gtk_widget_destroy(dlg);
}

static void
on_destroy(GtkWidget *w, LogWin *lw)
{
    netlog_disconnect(lw->listener);
    g_free(lw);
    the_win = NULL;
}

void
logwin_show(GtkWindow *parent)
{
    LogWin    *lw;
    GtkWidget *vb, *sw, *hb, *b, *note;
    PangoFontDescription *fd;

    if (the_win) {
        gtk_window_present(GTK_WINDOW(the_win->window));
        return;
    }
    lw = the_win = g_new0(LogWin, 1);
    lw->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(lw->window), _("Connection Log"));
    gtk_window_set_icon_name(GTK_WINDOW(lw->window), "pelicanmail");
    gtk_window_set_default_size(GTK_WINDOW(lw->window), 820, 460);
    if (parent)
        gtk_window_set_transient_for(GTK_WINDOW(lw->window), parent);
    g_signal_connect(lw->window, "destroy", G_CALLBACK(on_destroy), lw);

    vb = gtk_vbox_new(FALSE, 6);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 8);
    gtk_container_add(GTK_CONTAINER(lw->window), vb);

    note = gtk_label_new(_("Commands sent to the servers (→) and their answers (←). "
                           "Passwords and message contents are never logged."));
    gtk_misc_set_alignment(GTK_MISC(note), 0, 0.5);
    gtk_box_pack_start(GTK_BOX(vb), note, FALSE, FALSE, 0);

    lw->view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(lw->view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(lw->view), FALSE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(lw->view), 4);
    fd = pango_font_description_from_string("Monospace 9");
    gtk_widget_modify_font(lw->view, fd);
    pango_font_description_free(fd);
    lw->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(lw->view));
    gtk_text_buffer_create_tag(lw->buf, "gris", "foreground", "#808080", NULL);
    gtk_text_buffer_create_tag(lw->buf, "quien", "foreground", "#5A4A7A", NULL);
    gtk_text_buffer_create_tag(lw->buf, "envio", "foreground", "#1A56B8", NULL);
    gtk_text_buffer_create_tag(lw->buf, "info", "foreground", "#2E7D32", NULL);
    gtk_text_buffer_create_tag(lw->buf, "error", "foreground", "#C62828",
                               "weight", PANGO_WEIGHT_BOLD, NULL);
    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), lw->view);
    gtk_box_pack_start(GTK_BOX(vb), sw, TRUE, TRUE, 0);

    hb = gtk_hbox_new(FALSE, 6);
    gtk_box_pack_start(GTK_BOX(vb), hb, FALSE, FALSE, 0);
    lw->follow = gtk_check_button_new_with_mnemonic(_("_Follow the end"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(lw->follow), TRUE);
    gtk_box_pack_start(GTK_BOX(hb), lw->follow, FALSE, FALSE, 0);
    lw->errors_only = gtk_check_button_new_with_mnemonic(_("Only _errors"));
    g_signal_connect(lw->errors_only, "toggled", G_CALLBACK(on_errors_only), lw);
    gtk_box_pack_start(GTK_BOX(hb), lw->errors_only, FALSE, FALSE, 0);

    b = gtk_button_new_from_stock(GTK_STOCK_CLOSE);
    g_signal_connect_swapped(b, "clicked", G_CALLBACK(gtk_widget_destroy), lw->window);
    gtk_box_pack_end(GTK_BOX(hb), b, FALSE, FALSE, 0);
    b = gtk_button_new_from_stock(GTK_STOCK_SAVE_AS);
    g_signal_connect(b, "clicked", G_CALLBACK(on_save), lw);
    gtk_box_pack_end(GTK_BOX(hb), b, FALSE, FALSE, 0);
    b = gtk_button_new_from_stock(GTK_STOCK_CLEAR);
    g_signal_connect(b, "clicked", G_CALLBACK(on_clear), lw);
    gtk_box_pack_end(GTK_BOX(hb), b, FALSE, FALSE, 0);

    lw->listener = netlog_connect(on_new_lines, lw);
    reload(lw);
    gtk_widget_show_all(lw->window);
}
