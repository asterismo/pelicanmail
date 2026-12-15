/* prefs.c - preferencias de lectura y redacción
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 *
 * Se guardan en el grupo [lectura] de pelicanmail.conf.
 */
#include "prefs.h"

#include <glib/gstdio.h>

typedef struct {
    guint     id;
    PrefsFunc f;
    gpointer  data;
} Listener;

static gboolean loaded;
static gboolean plain_mono = TRUE;
static gboolean prefer_html;
static char    *font;
static GList   *listeners;
static guint    next_id = 1;

static char *
conf_path(void)
{
    return g_build_filename(g_get_user_config_dir(), "pelicanmail", "pelicanmail.conf", NULL);
}

static void
load(void)
{
    GKeyFile *kf;
    char     *p;

    if (loaded)
        return;
    loaded = TRUE;
    kf = g_key_file_new();
    p = conf_path();
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
        GError *e = NULL;
        gboolean v = g_key_file_get_boolean(kf, "lectura", "texto_plano", &e);
        if (!e)
            plain_mono = v;
        g_clear_error(&e);
        prefer_html = g_key_file_get_boolean(kf, "lectura", "html", NULL);
        font = g_key_file_get_string(kf, "lectura", "fuente", NULL);
    }
    if (!font || !*font) {
        g_free(font);
        font = g_strdup("Monospace 10");
    }
    g_free(p);
    g_key_file_free(kf);
}

static void
save_and_notify(void)
{
    GKeyFile *kf = g_key_file_new();
    char     *p = conf_path(), *dir = g_path_get_dirname(p), *data;
    GList    *l;

    g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_boolean(kf, "lectura", "texto_plano", plain_mono);
    g_key_file_set_boolean(kf, "lectura", "html", prefer_html);
    g_key_file_set_string(kf, "lectura", "fuente", font);
    data = g_key_file_to_data(kf, NULL, NULL);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(p, data, -1, NULL);
    g_free(data);
    g_free(dir);
    g_free(p);
    g_key_file_free(kf);
    for (l = listeners; l; ) {   /* el aviso puede desconectar */
        Listener *x = l->data;
        l = l->next;
        x->f(x->data);
    }
}

gboolean    prefs_plain_mono(void)  { load(); return plain_mono; }
gboolean    prefs_prefer_html(void) { load(); return prefer_html; }
const char *prefs_body_font(void)   { load(); return font; }

void
prefs_set_plain_mono(gboolean on)
{
    load();
    plain_mono = on;
    save_and_notify();
}

void
prefs_set_prefer_html(gboolean on)
{
    load();
    prefer_html = on;
    save_and_notify();
}

void
prefs_set_body_font(const char *f)
{
    load();
    g_free(font);
    font = g_strdup(f && *f ? f : "Monospace 10");
    save_and_notify();
}

void
prefs_apply_font(GtkWidget *tv)
{
    PangoFontDescription *d = NULL;
    load();
    if (plain_mono)
        d = pango_font_description_from_string(font);
    gtk_widget_modify_font(tv, d);   /* NULL: la del tema */
    if (d)
        pango_font_description_free(d);
}

guint
prefs_connect(PrefsFunc f, gpointer data)
{
    Listener *x = g_new0(Listener, 1);
    x->id = next_id++;
    x->f = f;
    x->data = data;
    listeners = g_list_append(listeners, x);
    return x->id;
}

void
prefs_disconnect(guint id)
{
    GList *l;
    for (l = listeners; l; l = l->next)
        if (((Listener *) l->data)->id == id) {
            g_free(l->data);
            listeners = g_list_delete_link(listeners, l);
            return;
        }
}
