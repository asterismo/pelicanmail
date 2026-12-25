/* msgview.c - vista de un mensaje
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <glib/gstdio.h>
#include "msgview.h"
#include "message.h"
#include "attach.h"
#include "crypto.h"
#include "i18n.h"
#include "addrbook.h"
#include "icons.h"
#include "bodyview.h"
#include "prefs.h"

/* cabeceras del panel desplegable */
enum { H_FROM, H_TO, H_CC, H_DATE, H_N };
static const char *hdr_names[H_N] = { N_("From:"), N_("To:"), N_("Cc:"), N_("Date:") };

/* columnas de la lista de adjuntos */
enum { AT_ICON, AT_NAME, AT_TYPE, AT_SIZESTR, AT_SIZE, AT_INDEX, AT_MARKUP, AT_THUMB, AT_N };

#define THUMB_W 80
#define THUMB_H 64
#define THUMB_MAX_BYTES (15 * 1024 * 1024)

struct _MsgView {
    GtkWidget     *box;
    GtkWidget     *crypto_bar, *crypto_img, *crypto_label;
    /* encabezado compacto: asunto + remitente + fecha + botón (+) */
    GtkWidget     *c_subject, *c_from, *c_date, *expand_btn, *expand_img;
    GtkWidget     *c_from_box, *c_from_btn;   /* remitente + botón de la libreta */
    GtkWidget     *c_rcpt;                    /* «Para: … · Cc: …» en un renglón */
    char          *c_from_name, *c_from_email;
    guint          ab_listener;
    GtkWidget     *hdr_table;
    GtkWidget     *hdr_key[H_N], *hdr_val[H_N];
    gboolean       expanded;
    /* cuerpo y barra lateral de adjuntos */
    GtkWidget     *paned, *text_sw;
    gboolean       attach_bottom;   /* adjuntos debajo del texto (3 columnas) */
    GtkWidget     *text;
    GtkTextBuffer *buf;
    GtkWidget     *attach_pane, *attach_title, *attach_sw, *attach_view;
    GtkListStore  *attach_store;
    GMimeMessage  *msg;
    GPtrArray     *atts;
    gboolean       thumbs;   /* miniaturas de imágenes adjuntas */
    CryptoInfo    *ci;       /* resultado de descifrar/verificar */
    /* cuerpo: texto plano y/o HTML; barra para pasar de uno al otro */
    char          *plain, *html;
    gboolean       show_html;
    GtkWidget     *html_bar, *html_label, *btn_text, *btn_html, *btn_browser;
    gboolean       html_bar_busy;
    guint          prefs_listener;
    gboolean       headers_only;   /* copia sin cuerpo: está bajando */
};

static void render_body(MsgView *mv);

/* ---------- diálogos de error ---------- */

static void
show_error(GtkWidget *w, const char *what, GError *err)
{
    GtkWidget *dlg = gtk_message_dialog_new(
        GTK_WINDOW(gtk_widget_get_toplevel(w)), GTK_DIALOG_MODAL,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", what);
    if (err)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
                                                 "%s", err->message);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

/* ---------- acciones sobre adjuntos ---------- */

static GMimePart *
att_part(MsgView *mv, guint i)
{
    return (mv->atts && i < mv->atts->len) ? g_ptr_array_index(mv->atts, i) : NULL;
}

static void
do_open(MsgView *mv, guint i, GAppInfo *app)
{
    GError    *err = NULL;
    GMimePart *part = att_part(mv, i);

    if (part && !attach_open(part, i, app, mv->box, &err)) {
        show_error(mv->box, _("Could not open the attachment"), err);
        g_clear_error(&err);
    }
}

static void
do_save_as(MsgView *mv, guint i)
{
    GMimePart *part = att_part(mv, i);
    GtkWidget *dlg;
    char      *name;

    if (!part)
        return;
    name = attach_filename(part, i);
    dlg = gtk_file_chooser_dialog_new(_("Save Attachment"),
              GTK_WINDOW(gtk_widget_get_toplevel(mv->box)),
              GTK_FILE_CHOOSER_ACTION_SAVE,
              GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
              GTK_STOCK_SAVE, GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), name);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg),
        g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD)
            ? g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD) : g_get_home_dir());

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char   *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        GError *err = NULL;
        if (!attach_save(part, path, &err)) {
            show_error(mv->box, _("Could not save the attachment"), err);
            g_clear_error(&err);
        }
        g_free(path);
    }
    gtk_widget_destroy(dlg);
    g_free(name);
}

static char *
unique_path(const char *dir, const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    int   n = 1;

    while (g_file_test(path, G_FILE_TEST_EXISTS)) {
        const char *dot = strrchr(name, '.');
        char       *alt;
        g_free(path);
        if (dot && dot != name)
            alt = g_strdup_printf("%.*s (%d)%s", (int) (dot - name), name, n++, dot);
        else
            alt = g_strdup_printf("%s (%d)", name, n++);
        path = g_build_filename(dir, alt, NULL);
        g_free(alt);
    }
    return path;
}

static void
on_save_all(GtkButton *b, MsgView *mv)
{
    GtkWidget *dlg;
    guint      i;

    if (!mv->atts || mv->atts->len == 0)
        return;
    dlg = gtk_file_chooser_dialog_new(_("Save All Attachments In…"),
              GTK_WINDOW(gtk_widget_get_toplevel(mv->box)),
              GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
              GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
              GTK_STOCK_SAVE, GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg),
        g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD)
            ? g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD) : g_get_home_dir());

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *dir = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        for (i = 0; i < mv->atts->len; i++) {
            GMimePart *part = att_part(mv, i);
            char      *name = attach_filename(part, i);
            char      *path = unique_path(dir, name);
            GError    *err = NULL;
            if (!attach_save(part, path, &err)) {
                show_error(mv->box, _("Could not save an attachment"), err);
                g_clear_error(&err);
            }
            g_free(path);
            g_free(name);
        }
        g_free(dir);
    }
    gtk_widget_destroy(dlg);
}

/* ---------- elegir aplicación (GTK2 no trae GtkAppChooser) ---------- */

enum { A_ICON, A_NAME, A_APP, A_N };

static gint
cmp_apps(gconstpointer a, gconstpointer b)
{
    return g_utf8_collate(g_app_info_get_name((GAppInfo *) a),
                          g_app_info_get_name((GAppInfo *) b));
}

static void
on_app_row_activated(GtkTreeView *tv, GtkTreePath *p, GtkTreeViewColumn *c, GtkDialog *dlg)
{
    gtk_dialog_response(dlg, GTK_RESPONSE_ACCEPT);
}

/* Devuelve la aplicación elegida (nueva referencia) o NULL. */
static GAppInfo *
choose_app(GtkWidget *parent, const char *filename, const char *mime,
           gboolean *remember)
{
    GtkWidget    *dlg, *sw, *tv, *chk, *lbl, *area;
    GtkListStore *store = gtk_list_store_new(A_N, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_APP_INFO);
    GtkCellRenderer   *r;
    GtkTreeViewColumn *col;
    GList        *all = g_list_sort(g_app_info_get_all(), cmp_apps), *l;
    GAppInfo     *chosen = NULL;
    char         *msg;

    for (l = all; l; l = l->next) {
        GAppInfo   *app = l->data;
        GtkTreeIter it;
        if (!g_app_info_should_show(app))
            continue;
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, A_ICON, g_app_info_get_icon(app),
                           A_NAME, g_app_info_get_name(app), A_APP, app, -1);
    }
    g_list_free_full(all, g_object_unref);

    dlg = gtk_dialog_new_with_buttons(_("Open With…"),
              GTK_WINDOW(gtk_widget_get_toplevel(parent)), GTK_DIALOG_MODAL,
              GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
              GTK_STOCK_OPEN, GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 380, 440);
    area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(area), 6);
    gtk_box_set_spacing(GTK_BOX(area), 6);

    msg = g_markup_printf_escaped(_("Choose the application to open "
                                    "<b>%s</b>\n<small>(%s)</small>"),
                                  filename, mime);
    lbl = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(lbl), msg);
    gtk_misc_set_alignment(GTK_MISC(lbl), 0, 0.5);
    g_free(msg);
    gtk_box_pack_start(GTK_BOX(area), lbl, FALSE, FALSE, 0);

    tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(tv), FALSE);
    gtk_tree_view_set_search_column(GTK_TREE_VIEW(tv), A_NAME);
    col = gtk_tree_view_column_new();
    r = gtk_cell_renderer_pixbuf_new();
    g_object_set(r, "stock-size", GTK_ICON_SIZE_LARGE_TOOLBAR, NULL);
    gtk_tree_view_column_pack_start(col, r, FALSE);
    gtk_tree_view_column_add_attribute(col, r, "gicon", A_ICON);
    r = gtk_cell_renderer_text_new();
    gtk_tree_view_column_pack_start(col, r, TRUE);
    gtk_tree_view_column_add_attribute(col, r, "text", A_NAME);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
    g_signal_connect(tv, "row-activated", G_CALLBACK(on_app_row_activated), dlg);

    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sw), tv);
    gtk_box_pack_start(GTK_BOX(area), sw, TRUE, TRUE, 0);

    msg = g_strdup_printf(_("_Always use for %s"), mime);
    chk = gtk_check_button_new_with_mnemonic(msg);
    g_free(msg);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), TRUE);
    gtk_box_pack_start(GTK_BOX(area), chk, FALSE, FALSE, 0);

    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        GtkTreeModel *model;
        GtkTreeIter   it;
        if (gtk_tree_selection_get_selected(
                gtk_tree_view_get_selection(GTK_TREE_VIEW(tv)), &model, &it))
            gtk_tree_model_get(model, &it, A_APP, &chosen, -1);
        *remember = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk));
    }
    gtk_widget_destroy(dlg);
    return chosen;
}

static void
do_open_choose(MsgView *mv, guint i)
{
    GMimePart *part = att_part(mv, i);
    char      *name, *mime, *ctype;
    GAppInfo  *app;
    gboolean   remember = FALSE;

    if (!part)
        return;
    name = attach_filename(part, i);
    mime = attach_content_type(part, name);
    ctype = g_content_type_from_mime_type(mime);
    app = choose_app(mv->box, name, mime, &remember);
    if (app) {
        if (remember && ctype) {
            GError *err = NULL;
            /* queda en ~/.config/mimeapps.list: la próxima vez basta un clic */
            if (!g_app_info_set_as_default_for_type(app, ctype, &err)) {
                g_warning("No se pudo guardar la asociación: %s", err->message);
                g_clear_error(&err);
            }
        }
        do_open(mv, i, app);
        g_object_unref(app);
    }
    g_free(ctype);
    g_free(mime);
    g_free(name);
}

/* ---------- menú contextual ---------- */

static guint
widget_index(GtkWidget *w)
{
    return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w), "att-index"));
}

static void
on_menu_open(GtkMenuItem *item, MsgView *mv)
{
    do_open(mv, widget_index(GTK_WIDGET(item)), NULL);
}

static void
on_menu_open_with(GtkMenuItem *item, MsgView *mv)
{
    GAppInfo *app = g_object_get_data(G_OBJECT(item), "app");
    do_open(mv, widget_index(GTK_WIDGET(item)), app);
}

static void
on_menu_choose_app(GtkMenuItem *item, MsgView *mv)
{
    do_open_choose(mv, widget_index(GTK_WIDGET(item)));
}

static void
on_menu_save(GtkMenuItem *item, MsgView *mv)
{
    do_save_as(mv, widget_index(GTK_WIDGET(item)));
}

static GtkWidget *
menu_item(GtkWidget *menu, const char *stock, const char *label, guint idx,
          GCallback cb, MsgView *mv)
{
    GtkWidget *item;

    if (stock) {
        item = gtk_image_menu_item_new_with_mnemonic(label);
        gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(item),
            gtk_image_new_from_stock(stock, GTK_ICON_SIZE_MENU));
    } else {
        item = gtk_menu_item_new_with_mnemonic(label);
    }
    g_object_set_data(G_OBJECT(item), "att-index", GUINT_TO_POINTER(idx));
    if (cb)
        g_signal_connect(item, "activate", cb, mv);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    return item;
}

static void
popup_attach_menu(MsgView *mv, guint idx, GdkEventButton *ev)
{
    GMimePart *part = att_part(mv, idx);
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *with, *sub;
    char      *name = attach_filename(part, idx);
    char      *mime = attach_content_type(part, name);
    char      *ctype = g_content_type_from_mime_type(mime);
    GList     *apps = ctype ? g_app_info_get_all_for_type(ctype) : NULL;
    GAppInfo  *def = ctype ? g_app_info_get_default_for_type(ctype, FALSE) : NULL;
    GList     *l;

    menu_item(menu, GTK_STOCK_OPEN, _("_Open"), idx, G_CALLBACK(on_menu_open), mv);

    /* la aplicación por defecto siempre primero, aunque falte en la caché */
    if (def) {
        for (l = apps; l; l = l->next)
            if (g_app_info_equal(l->data, def))
                break;
        if (l) {
            apps = g_list_remove_link(apps, l);
            g_list_free_full(l, g_object_unref);
        }
        apps = g_list_prepend(apps, def);
    }

    with = menu_item(menu, NULL, _("Open _With"), idx, NULL, mv);
    sub = gtk_menu_new();
    for (l = apps; l; l = l->next) {
        GAppInfo  *app = l->data;
        GtkWidget *it = gtk_image_menu_item_new_with_label(g_app_info_get_name(app));
        GIcon     *icon = g_app_info_get_icon(app);
        if (icon)
            gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(it),
                gtk_image_new_from_gicon(icon, GTK_ICON_SIZE_MENU));
        g_object_set_data(G_OBJECT(it), "att-index", GUINT_TO_POINTER(idx));
        g_object_set_data_full(G_OBJECT(it), "app", g_object_ref(app), g_object_unref);
        g_signal_connect(it, "activate", G_CALLBACK(on_menu_open_with), mv);
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), it);
    }
    if (apps)
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new());
    menu_item(sub, NULL, _("_Other Application…"), idx, G_CALLBACK(on_menu_choose_app), mv);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(with), sub);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    menu_item(menu, GTK_STOCK_SAVE_AS, _("_Save As…"), idx, G_CALLBACK(on_menu_save), mv);

    gtk_widget_show_all(menu);
    gtk_menu_popup(GTK_MENU(menu), NULL, NULL, NULL, NULL,
                   ev ? ev->button : 0, ev ? ev->time : gtk_get_current_event_time());

    g_list_free_full(apps, g_object_unref);
    g_free(ctype);
    g_free(mime);
    g_free(name);
}

/* ---------- lista de adjuntos ---------- */

static gboolean
selected_attach(MsgView *mv, guint *idx)
{
    GtkTreeModel *model;
    GtkTreeIter   it;

    if (!gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(mv->attach_view)), &model, &it))
        return FALSE;
    gtk_tree_model_get(model, &it, AT_INDEX, idx, -1);
    return TRUE;
}

/* Con aplicación asociada: se abre directo. Sin ella: se pregunta una vez
 * (y se recuerda), en lugar de pedir que se escriba un comando. */
static void
open_default_or_choose(MsgView *mv, guint i)
{
    GMimePart *part = att_part(mv, i);
    char      *name, *mime, *ctype;
    GAppInfo  *def = NULL;

    if (!part)
        return;
    name = attach_filename(part, i);
    mime = attach_content_type(part, name);
    ctype = g_content_type_from_mime_type(mime);
    if (ctype)
        def = g_app_info_get_default_for_type(ctype, FALSE);
    if (def) {
        do_open(mv, i, def);
        g_object_unref(def);
    } else {
        do_open_choose(mv, i);
    }
    g_free(ctype);
    g_free(mime);
    g_free(name);
}

static void
on_attach_row_activated(GtkTreeView *tv, GtkTreePath *p, GtkTreeViewColumn *c, MsgView *mv)
{
    guint i;
    if (selected_attach(mv, &i))
        open_default_or_choose(mv, i);
}

static gboolean
on_attach_view_press(GtkWidget *w, GdkEventButton *ev, MsgView *mv)
{
    GtkTreePath *path;
    guint        i;

    if (ev->type != GDK_BUTTON_PRESS || ev->button != 3)
        return FALSE;
    if (gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), (gint) ev->x, (gint) ev->y,
                                      &path, NULL, NULL, NULL)) {
        gtk_tree_selection_select_path(gtk_tree_view_get_selection(GTK_TREE_VIEW(w)), path);
        gtk_tree_path_free(path);
    }
    if (selected_attach(mv, &i))
        popup_attach_menu(mv, i, ev);
    return TRUE;
}

static gboolean
on_attach_popup_menu(GtkWidget *w, MsgView *mv)   /* Shift+F10 / tecla menú */
{
    guint i;
    if (selected_attach(mv, &i))
        popup_attach_menu(mv, i, NULL);
    return TRUE;
}

static void
on_attach_open_btn(GtkButton *b, MsgView *mv)
{
    guint i;
    if (selected_attach(mv, &i))
        open_default_or_choose(mv, i);
}

static void
on_attach_save_btn(GtkButton *b, MsgView *mv)
{
    guint i;
    if (selected_attach(mv, &i))
        do_save_as(mv, i);
}

/* Al soltar: se extrae el adjunto a un temporal y se entrega su URI;
 * el administrador de archivos hace la copia al destino. */
static void
on_attach_drag_data_get(GtkWidget *w, GdkDragContext *ctx, GtkSelectionData *sel,
                        guint info, guint time, MsgView *mv)
{
    guint      i;
    GMimePart *part;
    GError    *err = NULL;
    char      *path, *uri;
    char      *uris[2] = { NULL, NULL };

    if (!selected_attach(mv, &i) || !(part = att_part(mv, i)))
        return;
    path = attach_extract_temp(part, i, &err);
    if (!path) {
        g_warning("No se pudo preparar el adjunto: %s", err->message);
        g_clear_error(&err);
        return;
    }
    g_chmod(path, 0644);   /* la copia del usuario debe poder editarse */
    uri = g_filename_to_uri(path, NULL, NULL);
    uris[0] = uri;
    gtk_selection_data_set_uris(sel, uris);
    g_free(uri);
    g_free(path);
}

static void rebuild_attach_list(MsgView *mv);

/* ---------- miniaturas ---------- */

static void
thumb_size_prepared(GdkPixbufLoader *l, int w, int h, gpointer data)
{
    double scale = MIN((double) THUMB_W / w, (double) THUMB_H / h);
    if (scale < 1.0)
        gdk_pixbuf_loader_set_size(l, MAX(1, (int) (w * scale)), MAX(1, (int) (h * scale)));
}

/* Miniatura de una imagen adjunta, o NULL si no se puede decodificar */
static GdkPixbuf *
make_thumbnail(GMimePart *part, gssize size)
{
    GMimeDataWrapper *dw = g_mime_part_get_content(part);
    GMimeStream      *mem;
    GByteArray       *bytes;
    GdkPixbufLoader  *loader;
    GdkPixbuf        *pix = NULL;

    if (!dw || size <= 0 || size > THUMB_MAX_BYTES)
        return NULL;
    mem = g_mime_stream_mem_new();
    g_mime_data_wrapper_write_to_stream(dw, mem);
    bytes = g_mime_stream_mem_get_byte_array(GMIME_STREAM_MEM(mem));

    loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(thumb_size_prepared), NULL);
    if (gdk_pixbuf_loader_write(loader, bytes->data, bytes->len, NULL) &&
        gdk_pixbuf_loader_close(loader, NULL)) {
        pix = gdk_pixbuf_loader_get_pixbuf(loader);
        if (pix)
            pix = gdk_pixbuf_apply_embedded_orientation(pix);   /* fotos de celular */
    } else {
        gdk_pixbuf_loader_close(loader, NULL);
    }
    g_object_unref(loader);
    g_object_unref(mem);
    return pix;
}

/* Adjuntos al costado (diseño clásico, el mensaje es ancho) o debajo del
 * texto (3 columnas, el mensaje es angosto) */
void
msgview_set_attach_bottom(MsgView *mv, gboolean bottom)
{
    GtkWidget *p;

    if (mv->attach_bottom == bottom)
        return;
    mv->attach_bottom = bottom;
    g_object_ref(mv->text_sw);
    g_object_ref(mv->attach_pane);
    gtk_container_remove(GTK_CONTAINER(mv->paned), mv->text_sw);
    gtk_container_remove(GTK_CONTAINER(mv->paned), mv->attach_pane);
    gtk_widget_destroy(mv->paned);

    p = bottom ? gtk_vpaned_new() : gtk_hpaned_new();
    gtk_paned_pack1(GTK_PANED(p), mv->text_sw, TRUE, FALSE);
    gtk_paned_pack2(GTK_PANED(p), mv->attach_pane, FALSE, FALSE);
    g_object_unref(mv->text_sw);
    g_object_unref(mv->attach_pane);
    /* abajo: una franja baja con la lista; al costado: lo que pida */
    gtk_widget_set_size_request(mv->attach_sw, -1, bottom ? 90 : -1);
    gtk_box_pack_start(GTK_BOX(mv->box), p, TRUE, TRUE, 0);
    gtk_widget_show(p);
    mv->paned = p;
}

void
msgview_set_thumbnails(MsgView *mv, gboolean on)
{
    if (mv->thumbs == on)
        return;
    mv->thumbs = on;
    if (mv->atts)
        rebuild_attach_list(mv);
}

static void
rebuild_attach_list(MsgView *mv)
{
    guint  i;
    gint64 total = 0;
    char  *title, *tsize;
    GtkTreeIter it;

    gtk_list_store_clear(mv->attach_store);
    if (!mv->atts || mv->atts->len == 0) {
        gtk_widget_hide(mv->attach_pane);
        return;
    }
    for (i = 0; i < mv->atts->len; i++) {
        GMimePart *part = att_part(mv, i);
        char      *name = attach_filename(part, i);
        char      *mime = attach_content_type(part, name);
        char      *ctype = g_content_type_from_mime_type(mime);
        GIcon     *icon = ctype ? g_content_type_get_icon(ctype) : NULL;
        char      *desc = ctype ? g_content_type_get_description(ctype) : g_strdup(mime);
        gssize     size = attach_size(part);
        char      *ssize = g_format_size(size);

        total += size;
        gtk_list_store_append(mv->attach_store, &it);
        char      *markup = g_markup_printf_escaped(
            "%s\n<small><span foreground=\"#666666\">%s · %s</span></small>",
            name, ssize, desc);
        GdkPixbuf *thumb = (mv->thumbs && g_str_has_prefix(mime, "image/"))
                           ? make_thumbnail(part, size) : NULL;
        gtk_list_store_set(mv->attach_store, &it, AT_ICON, thumb ? NULL : icon,
                           AT_NAME, name,
                           AT_TYPE, desc, AT_SIZESTR, ssize, AT_SIZE, (gint64) size,
                           AT_INDEX, i, AT_MARKUP, markup, AT_THUMB, thumb, -1);
        if (thumb)
            g_object_unref(thumb);
        g_free(markup);
        if (icon) g_object_unref(icon);
        g_free(ssize); g_free(desc); g_free(ctype); g_free(mime); g_free(name);
    }

    /* que el ancho se recalcule: sin miniaturas grandes la columna se achica */
    gtk_tree_view_columns_autosize(GTK_TREE_VIEW(mv->attach_view));

    tsize = g_format_size(total);
    title = g_strdup_printf(ngettext("%u attachment\n%s", "%u attachments\n%s", mv->atts->len),
                            mv->atts->len, tsize);
    gtk_label_set_text(GTK_LABEL(mv->attach_title), title);
    g_free(title);
    g_free(tsize);

    gtk_widget_show(mv->attach_pane);
}

/* ---------- encabezado compacto / desplegado ---------- */

/* Nombres de una lista de direcciones (la dirección si no hay nombre);
 * los grupos se abren */
static void
append_names(GString *g, InternetAddressList *l)
{
    int i, n = l ? internet_address_list_length(l) : 0;

    for (i = 0; i < n; i++) {
        InternetAddress *a = internet_address_list_get_address(l, i);
        const char      *name = internet_address_get_name(a);
        if (INTERNET_ADDRESS_IS_GROUP(a)) {
            append_names(g, internet_address_group_get_members(INTERNET_ADDRESS_GROUP(a)));
            continue;
        }
        if (g->len)
            g_string_append(g, ", ");
        if (name && *name)
            g_string_append(g, name);
        else if (INTERNET_ADDRESS_IS_MAILBOX(a))
            g_string_append(g, internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(a)));
    }
}

/* Al lado del remitente: «Para: Ana · Cc: Bruno, Carla», en gris y
 * recortado; el globo tiene las direcciones completas */
static void
compact_recipients(MsgView *mv, GMimeMessage *msg)
{
    InternetAddressList *to = g_mime_message_get_to(msg);
    InternetAddressList *cc = g_mime_message_get_cc(msg);
    GString             *t = g_string_new(NULL), *c = g_string_new(NULL);
    GString             *m = g_string_new("<small><span foreground=\"#606060\">");
    char                *e, *tip_to, *tip_cc, *tip;

    append_names(t, to);
    append_names(c, cc);
    if (t->len) {
        e = g_markup_printf_escaped("<b>%s</b> %s", _("To:"), t->str);
        g_string_append(m, e);
        g_free(e);
    }
    if (c->len) {
        e = g_markup_printf_escaped("%s<b>%s</b> %s", t->len ? "   ·   " : "", _("Cc:"), c->str);
        g_string_append(m, e);
        g_free(e);
    }
    g_string_append(m, "</span></small>");
    gtk_label_set_markup(GTK_LABEL(mv->c_rcpt), (t->len || c->len) ? m->str : "");

    tip_to = to && internet_address_list_length(to)
             ? internet_address_list_to_string(to, NULL, FALSE) : NULL;
    tip_cc = cc && internet_address_list_length(cc)
             ? internet_address_list_to_string(cc, NULL, FALSE) : NULL;
    tip = (tip_to || tip_cc)
          ? g_strdup_printf("%s%s%s%s%s", tip_to ? _("To:") : "", tip_to ? " " : "",
                            tip_to ? tip_to : "", tip_to && tip_cc ? "\n" : "",
                            tip_cc ? "" : "")
          : NULL;
    if (tip && tip_cc) {
        char *x = g_strdup_printf("%s%s %s", tip, _("Cc:"), tip_cc);
        g_free(tip);
        tip = x;
    }
    gtk_widget_set_tooltip_text(mv->c_rcpt, tip);
    g_free(tip); g_free(tip_to); g_free(tip_cc);
    g_string_free(t, TRUE);
    g_string_free(c, TRUE);
    g_string_free(m, TRUE);
}

static void
apply_expanded(MsgView *mv)
{
    gtk_widget_set_visible(mv->hdr_table, mv->expanded);
    gtk_widget_set_visible(mv->c_from_box, !mv->expanded);
    gtk_image_set_from_stock(GTK_IMAGE(mv->expand_img),
                             mv->expanded ? GTK_STOCK_REMOVE : GTK_STOCK_ADD,
                             GTK_ICON_SIZE_MENU);
    gtk_widget_set_tooltip_text(mv->expand_btn, mv->expanded
                                ? _("Hide header details")
                                : _("Show all header details"));
}

static void
on_expand_clicked(GtkButton *b, MsgView *mv)
{
    mv->expanded = !mv->expanded;   /* se mantiene al cambiar de mensaje */
    apply_expanded(mv);
}

/* ---------- barra de estado criptográfico ---------- */

/* Colores de la barra: verde = firma verificada, amarillo = firma sin
 * verificar, rojo = firma inválida o no se pudo descifrar, azul = cifrado
 * sin firma */
static void
update_crypto_bar(MsgView *mv, CryptoInfo *ci)
{
    GString    *t = g_string_new(NULL);
    const char *bg, *stock;
    GdkColor    c;

    if (!ci || (!ci->encrypted && ci->sig_state == SIG_NONE)) {
        gtk_widget_hide(mv->crypto_bar);
        g_string_free(t, TRUE);
        return;
    }

    if (ci->encrypted && !ci->decrypted) {
        bg = "#ffd6d6"; stock = GTK_STOCK_DIALOG_ERROR;
        g_string_append_printf(t, _("<b>Encrypted message.</b> %s"), ci->decrypt_error);
    } else {
        switch (ci->sig_state) {
        case SIG_BAD:        bg = "#ffd6d6"; stock = GTK_STOCK_DIALOG_ERROR; break;
        case SIG_ERROR:
        case SIG_UNVERIFIED: bg = "#fff4c4"; stock = GTK_STOCK_DIALOG_WARNING; break;
        case SIG_GOOD:       bg = "#d7f5d7"; stock = GTK_STOCK_APPLY; break;
        default:             bg = "#dbe8fb"; stock = GTK_STOCK_DIALOG_AUTHENTICATION; break;
        }
        if (ci->encrypted) {
            char *e = g_markup_printf_escaped(_("<b>Encrypted message</b>, "
                                                "decrypted with your "
                                                "key%s%s."), ci->recipients ? " " : "",
                                              ci->recipients ? ci->recipients : "");
            g_string_append(t, e);
            g_free(e);
        }
        if (ci->sig_state != SIG_NONE) {
            char *e = g_markup_escape_text(ci->sig_summary ? ci->sig_summary : "", -1);
            if (t->len)
                g_string_append_c(t, '\n');
            if (ci->sig_state == SIG_GOOD || ci->sig_state == SIG_BAD)
                g_string_append_printf(t, "<b>%s</b>", e);
            else
                g_string_append(t, e);
            g_free(e);
        }
    }

    gdk_color_parse(bg, &c);
    gtk_widget_modify_bg(mv->crypto_bar, GTK_STATE_NORMAL, &c);
    gtk_image_set_from_stock(GTK_IMAGE(mv->crypto_img), stock, GTK_ICON_SIZE_BUTTON);
    gtk_label_set_markup(GTK_LABEL(mv->crypto_label), t->str);
    {
        char *plain = NULL, *tip;
        pango_parse_markup(t->str, -1, 0, NULL, &plain, NULL, NULL);
        tip = ci->sig_detail ? g_strconcat(plain ? plain : "", "\n\n", ci->sig_detail, NULL)
                             : g_strdup(plain);
        gtk_widget_set_tooltip_text(mv->crypto_bar, tip);
        g_free(tip);
        g_free(plain);
    }
    gtk_widget_show(mv->crypto_bar);
    g_string_free(t, TRUE);
}

/* ---------- API ---------- */

void
msgview_clear(MsgView *mv)
{
    int i;

    if (mv->atts) {
        g_ptr_array_free(mv->atts, TRUE);
        mv->atts = NULL;
    }
    if (mv->msg) {
        g_object_unref(mv->msg);
        mv->msg = NULL;
    }
    crypto_info_free(mv->ci);
    mv->ci = NULL;
    for (i = 0; i < H_N; i++)
        if (i == H_DATE)
            gtk_label_set_text(GTK_LABEL(mv->hdr_val[i]), "");
        else
            gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(mv->hdr_val[i])),
                                     "", -1);
    gtk_label_set_text(GTK_LABEL(mv->c_subject), "");
    gtk_label_set_text(GTK_LABEL(mv->c_from), "");
    gtk_label_set_text(GTK_LABEL(mv->c_rcpt), "");
    gtk_widget_set_tooltip_text(mv->c_rcpt, NULL);
    gtk_widget_hide(mv->c_from_btn);
    g_clear_pointer(&mv->c_from_name, g_free);
    g_clear_pointer(&mv->c_from_email, g_free);
    gtk_label_set_text(GTK_LABEL(mv->c_date), "");
    gtk_widget_set_sensitive(mv->expand_btn, FALSE);
    gtk_text_buffer_set_text(mv->buf, "", -1);
    gtk_widget_hide(mv->crypto_bar);
    g_clear_pointer(&mv->plain, g_free);
    g_clear_pointer(&mv->html, g_free);
    gtk_widget_hide(mv->html_bar);
    rebuild_attach_list(mv);
}

/* ---------- direcciones con botón «agregar a la libreta» ---------- */

typedef struct {
    char *name, *email;
} AddrBtn;

static void
addr_btn_free(gpointer p)
{
    AddrBtn *a = p;
    g_free(a->name);
    g_free(a->email);
    g_free(a);
}

static void
on_addr_btn(GtkButton *b, gpointer unused)
{
    AddrBtn    *a = g_object_get_data(G_OBJECT(b), "addr");
    const char *known = a ? addrbook_name_for(a->email) : NULL;
    if (a)
        addrbook_add_dialog(GTK_WINDOW(gtk_widget_get_toplevel(GTK_WIDGET(b))),
                            known ? known : a->name, a->email);
}

/* Botón chico: persona con «+» si no está en la libreta; persona sola si ya está */
static void
set_addr_btn(GtkWidget *b, const char *name, const char *email)
{
    AddrBtn   *a = g_new0(AddrBtn, 1);
    gboolean   have = addrbook_has(email);
    GtkWidget *img = gtk_bin_get_child(GTK_BIN(b));
    char      *tip;

    a->name = g_strdup(name);
    a->email = g_strdup(email);
    g_object_set_data_full(G_OBJECT(b), "addr", a, addr_btn_free);
    if (!img) {
        img = gtk_image_new();
        gtk_container_add(GTK_CONTAINER(b), img);
        gtk_widget_show(img);
    }
    gtk_image_set_from_pixbuf(GTK_IMAGE(img), icon_get(have ? ICON_CONTACT : ICON_CONTACT_ADD));
    tip = have ? g_strdup_printf(_("%s is in the address book (click to edit)"), email)
               : g_strdup_printf(_("Add %s to the address book"), email);
    gtk_widget_set_tooltip_text(b, tip);
    g_free(tip);
}

static GtkWidget *
new_addr_btn(void)
{
    GtkWidget *b = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_button_set_focus_on_click(GTK_BUTTON(b), FALSE);
    gtk_widget_set_can_focus(b, FALSE);
    g_signal_connect(b, "clicked", G_CALLBACK(on_addr_btn), NULL);
    {   /* sin el relleno del botón, para que no agrande la línea */
        GtkRcStyle *rc = gtk_rc_style_new();
        rc->xthickness = rc->ythickness = 0;
        gtk_widget_modify_style(b, rc);
        g_object_unref(rc);
    }
    return b;
}

/* Llena el cuadro de una cabecera (De/Para/Cc) con «Nombre <dir>» [+] , … */
static void
set_addr_hdr(MsgView *mv, int h, InternetAddressList *l)
{
    GtkTextView   *tv = GTK_TEXT_VIEW(mv->hdr_val[h]);
    GtkTextBuffer *b = gtk_text_view_get_buffer(tv);
    GtkTextIter    it;
    int            i, n = l ? internet_address_list_length(l) : 0, shown = 0;

    gtk_text_buffer_set_text(b, "", -1);
    gtk_text_buffer_get_end_iter(b, &it);
    for (i = 0; i < n; i++) {
        InternetAddress *ia = internet_address_list_get_address(l, i);
        const char      *name, *email;
        char            *txt;
        GtkTextChildAnchor *anchor;
        GtkWidget       *btn;

        if (!INTERNET_ADDRESS_IS_MAILBOX(ia))
            continue;
        name = internet_address_get_name(ia);
        email = internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(ia));
        if (shown++)
            gtk_text_buffer_insert_with_tags_by_name(b, &it, ",  ", -1, "small", NULL);
        if (name && *name) {
            txt = g_strdup_printf("%s ", name);
            gtk_text_buffer_insert_with_tags_by_name(b, &it, txt, -1, "small", "bold", NULL);
            g_free(txt);
            txt = g_strdup_printf("<%s>", email);
        } else {
            txt = g_strdup(email);
        }
        gtk_text_buffer_insert_with_tags_by_name(b, &it, txt, -1, "small", NULL);
        g_free(txt);
        anchor = gtk_text_buffer_create_child_anchor(b, &it);
        btn = new_addr_btn();
        set_addr_btn(btn, name, email);
        gtk_text_view_add_child_at_anchor(tv, btn, anchor);
        gtk_widget_show_all(btn);
    }
    gtk_widget_set_visible(mv->hdr_key[h], h != H_CC || shown);
    gtk_widget_set_visible(mv->hdr_val[h], h != H_CC || shown);
}

static void
refresh_addr_hdrs(MsgView *mv)
{
    if (!mv->msg)
        return;
    set_addr_hdr(mv, H_FROM, g_mime_message_get_from(mv->msg));
    set_addr_hdr(mv, H_TO, g_mime_message_get_to(mv->msg));
    set_addr_hdr(mv, H_CC, g_mime_message_get_cc(mv->msg));
    if (mv->c_from_email) {
        set_addr_btn(mv->c_from_btn, mv->c_from_name, mv->c_from_email);
        gtk_widget_show(mv->c_from_btn);
    }
}

static void
on_addrbook_changed(gpointer data)
{
    refresh_addr_hdrs(data);
}

/* Cuadro de texto de solo lectura con el fondo de la ventana (se copia
 * una vez, al crearse en pantalla; hacerlo en «style-set» cuelga GTK2) */
static void
on_addr_view_realize(GtkWidget *tv, gpointer data)
{
    GtkWidget *top = gtk_widget_get_toplevel(tv);
    GtkStyle  *st = gtk_widget_get_style(top ? top : tv);
    gtk_widget_modify_base(tv, GTK_STATE_NORMAL, &st->bg[GTK_STATE_NORMAL]);
}

static GtkWidget *
new_addr_view(void)
{
    GtkWidget     *tv = gtk_text_view_new();
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
    gtk_text_buffer_create_tag(b, "small", "scale", PANGO_SCALE_SMALL, NULL);
    gtk_text_buffer_create_tag(b, "bold", "weight", PANGO_WEIGHT_BOLD, NULL);
    g_signal_connect(tv, "realize", G_CALLBACK(on_addr_view_realize), NULL);
    return tv;
}

static void
set_hdr(MsgView *mv, int h, const char *val)
{
    gboolean show = (h != H_CC) || (val && *val);
    gtk_label_set_text(GTK_LABEL(mv->hdr_val[h]), val ? val : "");
    gtk_widget_set_visible(mv->hdr_key[h], show);
    gtk_widget_set_visible(mv->hdr_val[h], show);
}

/* ---------- cuerpo: texto o HTML ---------- */

static GMimeObject *
body_root(MsgView *mv)
{
    if (mv->ci && mv->ci->content)
        return mv->ci->content;
    return mv->msg ? g_mime_message_get_mime_part(mv->msg) : NULL;
}

static void
render_body(MsgView *mv)
{
    guint remote = 0;

    if (mv->show_html && mv->html) {
        gtk_widget_modify_font(mv->text, NULL);   /* el HTML trae su formato */
        remote = body_show_html(mv->text, mv->html, body_root(mv));
    } else if (!mv->plain && !mv->html && mv->headers_only) {
        /* copia de solo encabezados: el cuerpo está bajando */
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(mv->text));
        GtkTextIter    end;
        gtk_text_buffer_set_text(b, "", -1);
        gtk_text_buffer_get_end_iter(b, &end);
        gtk_text_buffer_insert_with_tags_by_name(b, &end, _("Downloading the message from the server…"),
                                                 -1, "gris", NULL);
    } else {
        char *t = mv->plain ? g_strdup(mv->plain)
                : mv->html ? msg_html_to_text(mv->html) : g_strdup("");
        prefs_apply_font(mv->text);
        body_show_text(mv->text, t);
        g_free(t);
    }

    /* la barra solo si el mensaje tiene HTML */
    if (!mv->html) {
        gtk_widget_hide(mv->html_bar);
        return;
    }
    mv->html_bar_busy = TRUE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mv->btn_html), mv->show_html);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mv->btn_text), !mv->show_html);
    mv->html_bar_busy = FALSE;
    if (mv->show_html && remote) {
        char *m = g_strdup_printf(ngettext("%u image from the internet is not shown "
                                           "(privacy)",
                                           "%u images from the internet are not shown "
                                           "(privacy)", remote), remote);
        gtk_label_set_text(GTK_LABEL(mv->html_label), m);
        g_free(m);
    } else {
        gtk_label_set_text(GTK_LABEL(mv->html_label),
                           mv->plain ? _("This message also comes in HTML")
                                     : _("This message comes in HTML"));
    }
    gtk_widget_show(mv->html_bar);
}

static void
on_body_mode(GtkToggleButton *b, MsgView *mv)
{
    if (mv->html_bar_busy || !gtk_toggle_button_get_active(b))
        return;
    mv->show_html = GTK_WIDGET(b) == mv->btn_html;
    render_body(mv);
}

static void
on_open_browser(GtkButton *b, MsgView *mv)
{
    GError *err = NULL;
    if (mv->html && !body_open_in_browser(mv->html, body_root(mv), &err)) {
        show_error(GTK_WIDGET(b), _("Could not open the message in the browser"), err);
        g_clear_error(&err);
    }
}

static void
on_prefs_changed(gpointer data)
{
    MsgView *mv = data;
    if (mv->msg)
        render_body(mv);
    else
        prefs_apply_font(mv->text);
}

static GtkWidget *
build_html_bar(MsgView *mv)
{
    GtkWidget *ev = gtk_event_box_new(), *hb = gtk_hbox_new(FALSE, 4), *img;
    GdkColor   c;

    gdk_color_parse("#EEF3FA", &c);
    gtk_widget_modify_bg(ev, GTK_STATE_NORMAL, &c);
    gtk_container_set_border_width(GTK_CONTAINER(hb), 2);
    img = gtk_image_new_from_stock(GTK_STOCK_INFO, GTK_ICON_SIZE_MENU);
    gtk_box_pack_start(GTK_BOX(hb), img, FALSE, FALSE, 2);
    mv->html_label = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(mv->html_label), 0, 0.5);
    gtk_label_set_ellipsize(GTK_LABEL(mv->html_label), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(hb), mv->html_label, TRUE, TRUE, 0);

    mv->btn_text = gtk_toggle_button_new_with_label(_("Text"));
    gtk_widget_set_tooltip_text(mv->btn_text, _("Show the message as plain text"));
    mv->btn_html = gtk_toggle_button_new_with_label("HTML");
    gtk_widget_set_tooltip_text(mv->btn_html,
        _("Show the formatted version (bold, links, embedded images)"));
    mv->btn_browser = gtk_button_new_with_label(_("Open in Browser"));
    gtk_widget_set_tooltip_text(mv->btn_browser,
        _("See the message exactly as it was designed. The browser may load images "
          "from the internet, and the sender can then know that you opened it."));
    gtk_button_set_image(GTK_BUTTON(mv->btn_browser),
                         gtk_image_new_from_stock(GTK_STOCK_NETWORK, GTK_ICON_SIZE_MENU));
    gtk_button_set_relief(GTK_BUTTON(mv->btn_browser), GTK_RELIEF_NONE);
    g_signal_connect(mv->btn_text, "toggled", G_CALLBACK(on_body_mode), mv);
    g_signal_connect(mv->btn_html, "toggled", G_CALLBACK(on_body_mode), mv);
    g_signal_connect(mv->btn_browser, "clicked", G_CALLBACK(on_open_browser), mv);
    gtk_box_pack_start(GTK_BOX(hb), mv->btn_text, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), mv->btn_html, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), mv->btn_browser, FALSE, FALSE, 4);
    gtk_container_add(GTK_CONTAINER(ev), hb);
    gtk_widget_show_all(hb);
    gtk_widget_set_no_show_all(ev, TRUE);
    mv->html_bar = ev;
    return ev;
}

gboolean
msgview_show_file(MsgView *mv, const char *path, GError **err)
{
    mv->headers_only = strstr(path, G_DIR_SEPARATOR_S ".encabezados" G_DIR_SEPARATOR_S) != NULL;
    GMimeMessage *msg = msg_load(path, err);
    char         *s, *m;
    GtkTextIter   start;

    if (!msg)
        return FALSE;
    msgview_clear(mv);
    mv->msg = msg;

    /* las direcciones del mensaje quedan como conocidas (autocompletar) */
    addrbook_learn_list(g_mime_message_get_from(msg));
    addrbook_learn_list(g_mime_message_get_addresses(msg, GMIME_ADDRESS_TYPE_REPLY_TO));
    addrbook_learn_list(g_mime_message_get_to(msg));
    addrbook_learn_list(g_mime_message_get_cc(msg));
    {
        InternetAddressList *fl = g_mime_message_get_from(msg);
        InternetAddress     *ia = (fl && internet_address_list_length(fl))
                                  ? internet_address_list_get_address(fl, 0) : NULL;
        if (ia && INTERNET_ADDRESS_IS_MAILBOX(ia)) {
            const char *n = internet_address_get_name(ia);
            mv->c_from_name = (n && *n) ? g_strdup(n) : NULL;
            mv->c_from_email = g_strdup(internet_address_mailbox_get_addr(
                                            INTERNET_ADDRESS_MAILBOX(ia)));
        }
    }
    refresh_addr_hdrs(mv);
    s = msg_date_string(msg);
    set_hdr(mv, H_DATE, s);
    gtk_label_set_text(GTK_LABEL(mv->c_date), s);
    g_free(s);

    {
        const char *subj = g_mime_message_get_subject(msg);
        s = (subj && *subj) ? g_utf8_make_valid(subj, -1) : g_strdup(_("(no subject)"));
        gtk_label_set_text(GTK_LABEL(mv->c_subject), s);
        g_free(s);
    }
    s = msg_from_display(msg);
    m = g_markup_printf_escaped("<small>%s</small>", s);
    gtk_label_set_markup(GTK_LABEL(mv->c_from), m);
    g_free(m); g_free(s);
    compact_recipients(mv, msg);
    gtk_widget_set_sensitive(mv->expand_btn, TRUE);
    apply_expanded(mv);

    /* descifrar y verificar antes de mostrar (gpg-agent puede pedir la frase) */
    mv->ci = crypto_process(msg);
    {
        GMimeObject *root = mv->ci->content ? mv->ci->content
                                            : g_mime_message_get_mime_part(msg);
        msg_body_parts(root, &mv->plain, &mv->html);
        mv->atts = msg_attachments_obj(root);
    }
    /* HTML de entrada: si se pidió en Ver, o si el mensaje no trae texto
     * plano y no se eligió leer todo en texto plano */
    mv->show_html = mv->html && (prefs_prefer_html() || (!mv->plain && !prefs_plain_mono()));
    render_body(mv);
    gtk_text_buffer_get_start_iter(mv->buf, &start);
    gtk_text_buffer_place_cursor(mv->buf, &start);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(mv->text), &start, 0, FALSE, 0, 0);

    update_crypto_bar(mv, mv->ci);
    rebuild_attach_list(mv);
    return TRUE;
}

void
msgview_free(MsgView *mv)
{
    addrbook_disconnect_changed(mv->ab_listener);
    prefs_disconnect(mv->prefs_listener);
    g_free(mv->plain);
    g_free(mv->html);
    if (mv->atts) g_ptr_array_free(mv->atts, TRUE);
    if (mv->msg) g_object_unref(mv->msg);
    crypto_info_free(mv->ci);
    g_free(mv->c_from_name);
    g_free(mv->c_from_email);
    g_free(mv);
}

/* Asunto del mensaje mostrado (nuevo), para títulos de ventana */
char *
msgview_title(MsgView *mv)
{
    const char *s = mv->msg ? g_mime_message_get_subject(mv->msg) : NULL;
    return (s && *s) ? g_utf8_make_valid(s, -1) : g_strdup(_("(no subject)"));
}

GtkWidget *
msgview_widget(MsgView *mv)
{
    return mv->box;
}

static GtkWidget *
small_button(const char *stock, const char *tip, GCallback cb, MsgView *mv)
{
    GtkWidget *b = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_button_set_focus_on_click(GTK_BUTTON(b), FALSE);
    gtk_container_add(GTK_CONTAINER(b), gtk_image_new_from_stock(stock, GTK_ICON_SIZE_MENU));
    gtk_widget_set_tooltip_text(b, tip);
    if (cb)
        g_signal_connect(b, "clicked", cb, mv);
    return b;
}

static GtkWidget *
build_header(MsgView *mv)
{
    GtkWidget *vbox, *row, *left;
    int        i;

    vbox = gtk_vbox_new(FALSE, 2);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 3);

    /* fila compacta */
    row = gtk_hbox_new(FALSE, 6);
    left = gtk_vbox_new(FALSE, 0);
    mv->c_subject = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(mv->c_subject), 0, 0.5);
    gtk_label_set_ellipsize(GTK_LABEL(mv->c_subject), PANGO_ELLIPSIZE_END);
    gtk_label_set_selectable(GTK_LABEL(mv->c_subject), TRUE);
    gtk_widget_set_can_focus(mv->c_subject, FALSE);
    {
        PangoFontDescription *fd = pango_font_description_from_string("Bold");
        gtk_widget_modify_font(mv->c_subject, fd);
        pango_font_description_free(fd);
    }
    mv->c_from = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(mv->c_from), 0, 0.5);
    gtk_label_set_ellipsize(GTK_LABEL(mv->c_from), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(left), mv->c_subject, FALSE, FALSE, 0);
    gtk_label_set_max_width_chars(GTK_LABEL(mv->c_from), 70);
    mv->c_from_box = gtk_hbox_new(FALSE, 2);
    gtk_box_pack_start(GTK_BOX(mv->c_from_box), mv->c_from, FALSE, FALSE, 0);
    mv->c_from_btn = new_addr_btn();
    gtk_box_pack_start(GTK_BOX(mv->c_from_box), mv->c_from_btn, FALSE, FALSE, 0);
    mv->c_rcpt = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(mv->c_rcpt), 0, 0.5);
    gtk_label_set_ellipsize(GTK_LABEL(mv->c_rcpt), PANGO_ELLIPSIZE_END);
    gtk_misc_set_padding(GTK_MISC(mv->c_rcpt), 10, 0);
    gtk_box_pack_start(GTK_BOX(mv->c_from_box), mv->c_rcpt, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(left), mv->c_from_box, FALSE, FALSE, 0);
    gtk_widget_show_all(mv->c_from_box);
    gtk_widget_set_no_show_all(mv->c_from_box, TRUE);
    gtk_widget_set_no_show_all(mv->c_from_btn, TRUE);
    gtk_widget_hide(mv->c_from_btn);
    gtk_box_pack_start(GTK_BOX(row), left, TRUE, TRUE, 0);

    mv->c_date = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(mv->c_date), 1, 0);
    gtk_box_pack_start(GTK_BOX(row), mv->c_date, FALSE, FALSE, 0);

    mv->expand_btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(mv->expand_btn), GTK_RELIEF_NONE);
    gtk_button_set_focus_on_click(GTK_BUTTON(mv->expand_btn), FALSE);
    mv->expand_img = gtk_image_new_from_stock(GTK_STOCK_ADD, GTK_ICON_SIZE_MENU);
    gtk_container_add(GTK_CONTAINER(mv->expand_btn), mv->expand_img);
    g_signal_connect(mv->expand_btn, "clicked", G_CALLBACK(on_expand_clicked), mv);
    gtk_box_pack_start(GTK_BOX(row), mv->expand_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), row, FALSE, FALSE, 0);

    /* detalles desplegables */
    mv->hdr_table = gtk_table_new(H_N, 2, FALSE);
    gtk_table_set_col_spacings(GTK_TABLE(mv->hdr_table), 8);
    gtk_table_set_row_spacings(GTK_TABLE(mv->hdr_table), 1);
    for (i = 0; i < H_N; i++) {
        char *m = g_markup_printf_escaped("<small><b>%s</b></small>", _(hdr_names[i]));
        mv->hdr_key[i] = gtk_label_new(NULL);
        gtk_label_set_markup(GTK_LABEL(mv->hdr_key[i]), m);
        g_free(m);
        gtk_misc_set_alignment(GTK_MISC(mv->hdr_key[i]), 1, 0);
        if (i == H_DATE) {
            mv->hdr_val[i] = gtk_label_new(NULL);
            gtk_label_set_selectable(GTK_LABEL(mv->hdr_val[i]), TRUE);
            gtk_misc_set_alignment(GTK_MISC(mv->hdr_val[i]), 0, 0);
            gtk_widget_set_can_focus(mv->hdr_val[i], FALSE);
        } else {
            /* direcciones con su botón «agregar a la libreta» */
            mv->hdr_val[i] = new_addr_view();
        }
        gtk_table_attach(GTK_TABLE(mv->hdr_table), mv->hdr_key[i], 0, 1, i, i + 1,
                         GTK_FILL, GTK_FILL, 0, 0);
        gtk_table_attach(GTK_TABLE(mv->hdr_table), mv->hdr_val[i], 1, 2, i, i + 1,
                         GTK_EXPAND | GTK_FILL, GTK_FILL, 0, 0);
    }
    gtk_widget_show_all(mv->hdr_table);
    gtk_widget_set_no_show_all(mv->hdr_key[H_CC], TRUE);
    gtk_widget_set_no_show_all(mv->hdr_val[H_CC], TRUE);
    gtk_widget_set_no_show_all(mv->hdr_table, TRUE);
    gtk_widget_hide(mv->hdr_table);
    gtk_box_pack_start(GTK_BOX(vbox), mv->hdr_table, FALSE, FALSE, 0);
    return vbox;
}

/* Ícono del tipo de archivo o miniatura de la imagen */
static void
icon_visible_func(GtkTreeViewColumn *c, GtkCellRenderer *r, GtkTreeModel *m,
                  GtkTreeIter *it, gpointer data)
{
    GdkPixbuf *thumb = NULL;
    GIcon     *icon = NULL;

    gtk_tree_model_get(m, it, AT_THUMB, &thumb, AT_ICON, &icon, -1);
    /* un solo renderizador: la miniatura si existe, si no el ícono del tipo */
    if (thumb)
        g_object_set(r, "gicon", NULL, "pixbuf", thumb, NULL);
    else
        g_object_set(r, "pixbuf", NULL, "gicon", icon, NULL);
    if (thumb) g_object_unref(thumb);
    if (icon) g_object_unref(icon);
}

static GtkWidget *
build_attach_pane(MsgView *mv)
{
    GtkWidget         *vbox, *bar, *img;
    GtkCellRenderer   *r;
    GtkTreeViewColumn *c;

    vbox = gtk_vbox_new(FALSE, 0);

    /* cabecera: clip + "3 adjuntos / 1,2 MB" + botones chicos */
    bar = gtk_hbox_new(FALSE, 2);
    img = gtk_image_new_from_pixbuf(icon_get(ICON_ATTACH));   /* el del tema puede faltar */
    gtk_box_pack_start(GTK_BOX(bar), img, FALSE, FALSE, 3);
    mv->attach_title = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(mv->attach_title), 0, 0.5);
    gtk_box_pack_start(GTK_BOX(bar), mv->attach_title, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
        small_button(GTK_STOCK_OPEN, _("Open the selected attachment"),
                     G_CALLBACK(on_attach_open_btn), mv), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar),
        small_button(GTK_STOCK_SAVE_AS, _("Save the selected attachment as…"),
                     G_CALLBACK(on_attach_save_btn), mv), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);

    /* lista lateral: ícono | nombre + (tamaño · tipo) en dos líneas */
    mv->attach_store = gtk_list_store_new(AT_N, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_STRING,
                                          G_TYPE_STRING, G_TYPE_INT64, G_TYPE_UINT,
                                          G_TYPE_STRING, GDK_TYPE_PIXBUF);
    mv->attach_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(mv->attach_store));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(mv->attach_view), FALSE);
    gtk_tree_view_set_rules_hint(GTK_TREE_VIEW(mv->attach_view), TRUE);
    gtk_widget_set_tooltip_text(mv->attach_view,
        _("Double click: open with the system program · Right click: open "
          "with… / save as… · Drag: copy to a folder"));

    c = gtk_tree_view_column_new();
    r = gtk_cell_renderer_pixbuf_new();
    g_object_set(r, "stock-size", GTK_ICON_SIZE_LARGE_TOOLBAR, "xpad", 2, NULL);
    gtk_tree_view_column_pack_start(c, r, FALSE);
    g_object_set(r, "ypad", 2, NULL);
    gtk_tree_view_column_set_cell_data_func(c, r, icon_visible_func, NULL, NULL);
    r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL);
    gtk_tree_view_column_pack_start(c, r, TRUE);
    gtk_tree_view_column_add_attribute(c, r, "markup", AT_MARKUP);
    gtk_tree_view_append_column(GTK_TREE_VIEW(mv->attach_view), c);

    g_signal_connect(mv->attach_view, "row-activated", G_CALLBACK(on_attach_row_activated), mv);
    g_signal_connect(mv->attach_view, "button-press-event", G_CALLBACK(on_attach_view_press), mv);
    g_signal_connect(mv->attach_view, "popup-menu", G_CALLBACK(on_attach_popup_menu), mv);

    /* arrastrar un adjunto hacia el escritorio o una carpeta */
    {
        static const GtkTargetEntry targets[] = { { "text/uri-list", 0, 0 } };
        gtk_tree_view_enable_model_drag_source(GTK_TREE_VIEW(mv->attach_view),
            GDK_BUTTON1_MASK, targets, G_N_ELEMENTS(targets), GDK_ACTION_COPY);
        g_signal_connect(mv->attach_view, "drag-data-get",
                         G_CALLBACK(on_attach_drag_data_get), mv);
    }

    mv->attach_sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(mv->attach_sw),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(mv->attach_sw), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(mv->attach_sw), mv->attach_view);
    gtk_box_pack_start(GTK_BOX(vbox), mv->attach_sw, TRUE, TRUE, 0);

    /* botón bien visible para guardar todo de una vez */
    {
        GtkWidget *b = gtk_button_new_with_mnemonic(_("Save _All…"));
        gtk_button_set_image(GTK_BUTTON(b),
            gtk_image_new_from_stock(GTK_STOCK_SAVE, GTK_ICON_SIZE_BUTTON));
        gtk_widget_set_tooltip_text(b, _("Save all attachments to a folder"));
        g_signal_connect(b, "clicked", G_CALLBACK(on_save_all), mv);
        gtk_box_pack_start(GTK_BOX(vbox), b, FALSE, FALSE, 3);
    }

    gtk_widget_set_size_request(vbox, 190, -1);
    gtk_widget_show_all(vbox);
    gtk_widget_hide(vbox);
    gtk_widget_set_no_show_all(vbox, TRUE);
    return vbox;
}

MsgView *
msgview_new(void)
{
    MsgView   *mv = g_new0(MsgView, 1);
    GtkWidget *hbox, *sw, *ev;

    mv->box = gtk_vbox_new(FALSE, 0);

    /* barra de cifrado/firma (una línea) */
    ev = gtk_event_box_new();
    {
        GdkColor c;
        gdk_color_parse("#fff4c4", &c);
        gtk_widget_modify_bg(ev, GTK_STATE_NORMAL, &c);
    }
    hbox = gtk_hbox_new(FALSE, 6);
    gtk_container_set_border_width(GTK_CONTAINER(hbox), 2);
    mv->crypto_img = gtk_image_new();
    mv->crypto_label = gtk_label_new(NULL);
    gtk_misc_set_alignment(GTK_MISC(mv->crypto_label), 0, 0.5);
    /* una línea por dato; si no entra se recorta y el texto completo
     * queda en el tooltip (el ajuste de línea de GTK2 no sigue el ancho) */
    gtk_label_set_ellipsize(GTK_LABEL(mv->crypto_label), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(hbox), mv->crypto_img, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(hbox), mv->crypto_label, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(ev), hbox);
    mv->crypto_bar = ev;
    gtk_widget_show_all(hbox);
    gtk_widget_set_no_show_all(mv->crypto_bar, TRUE);
    gtk_box_pack_start(GTK_BOX(mv->box), mv->crypto_bar, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(mv->box), build_header(mv), FALSE, FALSE, 0);
    mv->ab_listener = addrbook_connect_changed(on_addrbook_changed, mv);
    gtk_box_pack_start(GTK_BOX(mv->box), gtk_hseparator_new(), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(mv->box), build_html_bar(mv), FALSE, FALSE, 0);

    /* cuerpo a la izquierda, barra lateral de adjuntos a la derecha
     * (el divisor permite ensancharla) */
    mv->paned = gtk_hpaned_new();
    mv->text = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(mv->text), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(mv->text), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(mv->text), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(mv->text), 8);
    mv->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(mv->text));
    body_view_setup(mv->text);   /* enlaces que se abren con un clic */
    prefs_apply_font(mv->text);
    mv->prefs_listener = prefs_connect(on_prefs_changed, mv);
    sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(sw), mv->text);
    mv->text_sw = sw;
    gtk_paned_pack1(GTK_PANED(mv->paned), sw, TRUE, FALSE);

    mv->attach_pane = build_attach_pane(mv);
    gtk_paned_pack2(GTK_PANED(mv->paned), mv->attach_pane, FALSE, FALSE);
    gtk_box_pack_start(GTK_BOX(mv->box), mv->paned, TRUE, TRUE, 0);

    gtk_widget_set_sensitive(mv->expand_btn, FALSE);
    return mv;
}
