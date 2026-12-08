/* tbstyle.c - la barra de herramientas, normal o compacta
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 *
 * Es el mismo archivo en los seis programas de la familia (LynxView,
 * RhinoChat, PelicanMail, OtterNews, CrowFiler y OwlEdit), así la barra se
 * ve y se cambia igual en todos:
 *   - normal: íconos de 24 px con el nombre abajo (como NeXT y WindowMaker);
 *   - compacta: solo los íconos, de 16 px; el nombre queda en el globito.
 * Se cambia con Ver → Barra de herramientas compacta (Ctrl+Alt+H) y vale
 * para todas las barras y ventanas del programa. Se guarda aparte, en
 * ~/.config/PROGRAMA/barra.ini, para no mezclarse con la configuración
 * propia de cada uno.
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include "tbstyle.h"

static gboolean compact;
static char    *conf;       /* ~/.config/PROGRAMA/barra.ini */
static GSList  *bars;       /* GtkToolbar* vivas */
static GSList  *toggles;    /* GtkCheckMenuItem* o GtkToggleAction* vivas */
static gboolean syncing;

void
tbstyle_init(const char *app)
{
    GKeyFile *kf = g_key_file_new();

    g_free(conf);
    conf = g_build_filename(g_get_user_config_dir(), app, "barra.ini", NULL);
    if (g_key_file_load_from_file(kf, conf, G_KEY_FILE_NONE, NULL))
        compact = g_key_file_get_boolean(kf, "barra", "compacta", NULL);
    g_key_file_free(kf);
}

gboolean
tbstyle_compact(void)
{
    return compact;
}

static void
save(void)
{
    GKeyFile *kf = g_key_file_new();
    char     *dir, *data;

    if (!conf)
        return;
    g_key_file_set_boolean(kf, "barra", "compacta", compact);
    data = g_key_file_to_data(kf, NULL, NULL);
    dir = g_path_get_dirname(conf);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(conf, data, -1, NULL);
    g_free(dir);
    g_free(data);
    g_key_file_free(kf);
}

/* Las imágenes puestas a mano (un pixbuf, o un ícono con tamaño fijo)
 * no siguen el tamaño de la barra: se ajustan acá. */
static void
fit_image(GtkWidget *img, int px, GtkIconSize size)
{
    GdkPixbuf *orig;

    if (!GTK_IS_IMAGE(img))
        return;
    switch (gtk_image_get_storage_type(GTK_IMAGE(img))) {
    case GTK_IMAGE_PIXBUF:
        orig = g_object_get_data(G_OBJECT(img), "tbstyle-orig");
        if (!orig) {
            orig = gtk_image_get_pixbuf(GTK_IMAGE(img));
            if (!orig)
                return;
            g_object_set_data_full(G_OBJECT(img), "tbstyle-orig", g_object_ref(orig), g_object_unref);
        }
        if (gdk_pixbuf_get_width(orig) == px && gdk_pixbuf_get_height(orig) == px) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(img), orig);
        } else {
            GdkPixbuf *s = gdk_pixbuf_scale_simple(orig, px, px, GDK_INTERP_BILINEAR);
            gtk_image_set_from_pixbuf(GTK_IMAGE(img), s);
            g_object_unref(s);
        }
        break;
    case GTK_IMAGE_STOCK:
    case GTK_IMAGE_ICON_NAME:
    case GTK_IMAGE_GICON:
        g_object_set(img, "icon-size", size, NULL);
        break;
    default:
        break;
    }
}

static void
apply_item(GtkWidget *w, gpointer data)
{
    GtkIconSize size = GPOINTER_TO_INT(data);
    int         px = size == GTK_ICON_SIZE_SMALL_TOOLBAR ? 16 : 24;

    char       *have;

    if (g_object_get_data(G_OBJECT(w), "tbstyle-compact-only"))
        gtk_widget_set_visible(w, size == GTK_ICON_SIZE_SMALL_TOOLBAR);
    if (!GTK_IS_TOOL_BUTTON(w))
        return;
    /* en la compacta, el nombre del botón va en el globito */
    have = gtk_widget_get_tooltip_text(w);
    if (!have && gtk_tool_button_get_label(GTK_TOOL_BUTTON(w))) {
        char *tip = g_strdup(gtk_tool_button_get_label(GTK_TOOL_BUTTON(w)));
        char *u, *p;
        for (u = p = tip; *p; p++)   /* sin el _ del atajo */
            if (*p != '_' || p[1] == '_')
                *u++ = *p;
        *u = '\0';
        gtk_widget_set_tooltip_text(w, tip);
        g_free(tip);
    }
    g_free(have);
    fit_image(gtk_tool_button_get_icon_widget(GTK_TOOL_BUTTON(w)), px, size);
    /* un botón sin ícono (solo texto) no ensancha a todos los demás */
    if (!gtk_tool_button_get_icon_widget(GTK_TOOL_BUTTON(w)) &&
        !gtk_tool_button_get_stock_id(GTK_TOOL_BUTTON(w)) &&
        !gtk_tool_button_get_icon_name(GTK_TOOL_BUTTON(w)))
        gtk_tool_item_set_homogeneous(GTK_TOOL_ITEM(w), FALSE);
}

static void
apply(GtkWidget *tb)
{
    GtkIconSize size = compact ? GTK_ICON_SIZE_SMALL_TOOLBAR : GTK_ICON_SIZE_LARGE_TOOLBAR;

    gtk_toolbar_set_style(GTK_TOOLBAR(tb), compact ? GTK_TOOLBAR_ICONS : GTK_TOOLBAR_BOTH);
    gtk_toolbar_set_icon_size(GTK_TOOLBAR(tb), size);
    gtk_container_foreach(GTK_CONTAINER(tb), apply_item, GINT_TO_POINTER(size));
}

static void
bar_gone(gpointer data, GObject *gone)
{
    bars = g_slist_remove(bars, gone);
}

void
tbstyle_add(GtkWidget *toolbar)
{
    if (!GTK_IS_TOOLBAR(toolbar))
        return;
    if (!g_slist_find(bars, toolbar)) {
        bars = g_slist_prepend(bars, toolbar);
        g_object_weak_ref(G_OBJECT(toolbar), bar_gone, NULL);
    }
    apply(toolbar);
}

void
tbstyle_set(gboolean on)
{
    GSList *l;

    on = !!on;
    if (on == compact)
        return;
    compact = on;
    for (l = bars; l; l = l->next)
        apply(l->data);
    syncing = TRUE;   /* los otros menús (otras ventanas) quedan iguales */
    for (l = toggles; l; l = l->next)
        g_object_set(l->data, "active", compact, NULL);
    syncing = FALSE;
    save();
}

static void
on_toggled(GObject *t, gpointer data)
{
    gboolean on;

    if (syncing)
        return;
    g_object_get(t, "active", &on, NULL);
    tbstyle_set(on);
}

static void
toggle_gone(gpointer data, GObject *gone)
{
    toggles = g_slist_remove(toggles, gone);
}

/* Un GtkCheckMenuItem o una GtkToggleAction que maneja la opción. */
void
tbstyle_watch(gpointer toggle)
{
    g_object_set(toggle, "active", compact, NULL);
    toggles = g_slist_prepend(toggles, toggle);
    g_object_weak_ref(G_OBJECT(toggle), toggle_gone, NULL);
    g_signal_connect(toggle, "toggled", G_CALLBACK(on_toggled), NULL);
}

/* Un botón (o separador) que solo está en la barra compacta. Sirve para
 * barras con muchos botones, como la de LynxView: la normal lleva los
 * principales con su nombre y la compacta, todos. Llamarla antes de
 * tbstyle_add(). */
void
tbstyle_compact_only(GtkToolItem *item)
{
    g_object_set_data(G_OBJECT(item), "tbstyle-compact-only", GINT_TO_POINTER(1));
    gtk_widget_show_all(GTK_WIDGET(item));                /* lo de adentro, listo */
    gtk_widget_set_no_show_all(GTK_WIDGET(item), TRUE);   /* y el gtk_widget_show_all de la
                                                             ventana no lo toca */
}

/* El ítem del menú Ver, ya con su atajo, para los programas que arman los
 * menús a mano. */
GtkWidget *
tbstyle_menu_item(GtkAccelGroup *accel)
{
    GtkWidget *mi = gtk_check_menu_item_new_with_mnemonic(_("_Compact Toolbar"));
    if (accel)
        gtk_widget_add_accelerator(mi, "activate", accel, TBSTYLE_KEY, TBSTYLE_MODS,
                                   GTK_ACCEL_VISIBLE);
    gtk_widget_set_tooltip_text(mi, _("Only small icons in the toolbar, without the names"));
    tbstyle_watch(mi);
    return mi;
}
