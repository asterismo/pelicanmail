/* attach.c - manejo de adjuntos
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <glib/gstdio.h>
#include "attach.h"
#include "i18n.h"

static char *session_tmpdir = NULL;

char *
attach_filename(GMimePart *part, guint index)
{
    const char *fn = g_mime_part_get_filename(part);
    char       *base, *valid, *p;

    if (!fn || !*fn) {
        GMimeContentType *ct = g_mime_object_get_content_type(GMIME_OBJECT(part));
        char  *name;
        /* intentar una extensión razonable a partir del tipo */
        const char *sub = g_mime_content_type_get_media_subtype(ct);
        if (sub && strlen(sub) < 8 && !strchr(sub, '-') && !strchr(sub, '.'))
            name = g_strdup_printf("adjunto-%u.%s", index + 1, sub);
        else
            name = g_strdup_printf("adjunto-%u", index + 1);
        return name;
    }

    valid = g_utf8_make_valid(fn, -1);
    base = g_path_get_basename(valid);
    g_free(valid);
    for (p = base; *p; p++) {
        if ((guchar) *p < 0x20 || *p == '/' || *p == '\\')
            *p = '_';
    }
    while (base[0] == '.')
        base[0] = '_';
    if (!*base || strcmp(base, "_") == 0) {
        g_free(base);
        return g_strdup_printf("adjunto-%u", index + 1);
    }
    return base;
}

char *
attach_content_type(GMimePart *part, const char *filename)
{
    GMimeContentType *ct = g_mime_object_get_content_type(GMIME_OBJECT(part));
    char             *mime = g_mime_content_type_get_mime_type(ct);

    if (g_ascii_strcasecmp(mime, "application/octet-stream") == 0 && filename) {
        gboolean uncertain = FALSE;
        char *guess = g_content_type_guess(filename, NULL, 0, &uncertain);
        char *gmime = guess ? g_content_type_get_mime_type(guess) : NULL;
        g_free(guess);
        if (gmime) {
            g_free(mime);
            return gmime;
        }
    }
    return mime;
}

gssize
attach_size(GMimePart *part)
{
    GMimeDataWrapper *dw = g_mime_part_get_content(part);
    GMimeStream      *null;
    gssize            n;

    if (!dw)
        return 0;
    null = g_mime_stream_null_new();
    n = g_mime_data_wrapper_write_to_stream(dw, null);
    g_object_unref(null);
    return n;
}

gboolean
attach_save(GMimePart *part, const char *path, GError **err)
{
    GMimeDataWrapper *dw = g_mime_part_get_content(part);
    GMimeStream      *out;
    gssize            n;

    if (!dw) {
        g_set_error(err, G_FILE_ERROR, G_FILE_ERROR_INVAL, _("The attachment is empty"));
        return FALSE;
    }
    out = g_mime_stream_fs_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600, err);
    if (!out)
        return FALSE;
    n = g_mime_data_wrapper_write_to_stream(dw, out);
    g_mime_stream_flush(out);
    g_object_unref(out);   /* cierra el descriptor */
    if (n < 0) {
        g_set_error(err, G_FILE_ERROR, G_FILE_ERROR_IO,
                    _("Could not write “%s”"), path);
        return FALSE;
    }
    return TRUE;
}

static const char *
get_session_tmpdir(GError **err)
{
    if (!session_tmpdir) {
        char *base = g_build_filename(g_get_user_cache_dir(), "pelicanmail", NULL);
        char *tmpl;
        g_mkdir_with_parents(base, 0700);
        tmpl = g_build_filename(base, "adjuntos-XXXXXX", NULL);
        g_free(base);
        if (!g_mkdtemp_full(tmpl, 0700)) {
            g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno),
                        _("Could not create the temporary directory: %s"),
                        g_strerror(errno));
            g_free(tmpl);
            return NULL;
        }
        session_tmpdir = tmpl;
    }
    return session_tmpdir;
}

char *
attach_extract_temp(GMimePart *part, guint index, GError **err)
{
    const char *dir = get_session_tmpdir(err);
    char       *name, *sub, *path;

    if (!dir)
        return NULL;
    /* un subdirectorio por extracción: evita choques de nombres iguales */
    sub = g_build_filename(dir, "XXXXXX", NULL);
    if (!g_mkdtemp_full(sub, 0700)) {
        g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno),
                    "%s", g_strerror(errno));
        g_free(sub);
        return NULL;
    }
    name = attach_filename(part, index);
    path = g_build_filename(sub, name, NULL);
    g_free(name);
    g_free(sub);

    if (!attach_save(part, path, err)) {
        g_free(path);
        return NULL;
    }
    g_chmod(path, 0400); /* solo lectura: es una copia temporal */
    return path;
}

static gboolean
confirm_executable(GtkWidget *parent, const char *name)
{
    GtkWidget *dlg;
    gint       resp;

    dlg = gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(parent)),
                                 GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING,
                                 GTK_BUTTONS_NONE,
                                 _("“%s” may be an executable program."), name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
        _("Opening programs received by email is dangerous. Do you want to open it anyway?"));
    gtk_dialog_add_buttons(GTK_DIALOG(dlg),
                           GTK_STOCK_CANCEL, GTK_RESPONSE_CANCEL,
                           GTK_STOCK_OPEN, GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
    resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    return resp == GTK_RESPONSE_ACCEPT;
}

gboolean
attach_open(GMimePart *part, guint index, GAppInfo *app,
            GtkWidget *parent, GError **err)
{
    char     *name = attach_filename(part, index);
    char     *mime = attach_content_type(part, name);
    char     *ctype = g_content_type_from_mime_type(mime);
    char     *path = NULL;
    gboolean  ok = FALSE;

    if (ctype && g_content_type_can_be_executable(ctype) &&
        !g_content_type_is_a(ctype, "text/plain") &&
        !confirm_executable(parent, name)) {
        ok = TRUE; /* cancelado por el usuario: no es un error */
        goto out;
    }

    path = attach_extract_temp(part, index, err);
    if (!path)
        goto out;

    if (app)
        g_object_ref(app);
    else if (ctype)
        app = g_app_info_get_default_for_type(ctype, FALSE);

    if (app) {
        GFile               *file = g_file_new_for_path(path);
        GList               *files = g_list_append(NULL, file);
        GdkAppLaunchContext *ctx = gdk_app_launch_context_new();

        gdk_app_launch_context_set_screen(ctx, gtk_widget_get_screen(parent));
        ok = g_app_info_launch(app, files, G_APP_LAUNCH_CONTEXT(ctx), err);
        g_object_unref(ctx);
        g_list_free(files);
        g_object_unref(file);
        g_object_unref(app);
    } else {
        /* sin asociación registrada: delegar en xdg-open */
        char *argv[] = { "xdg-open", path, NULL };
        ok = g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
                           NULL, NULL, NULL, err);
    }

out:
    g_free(path);
    g_free(ctype);
    g_free(mime);
    g_free(name);
    return ok;
}

static void
rm_rf(const char *path)
{
    GDir       *dir;
    const char *e;

    if (g_file_test(path, G_FILE_TEST_IS_DIR) &&
        !g_file_test(path, G_FILE_TEST_IS_SYMLINK) &&
        (dir = g_dir_open(path, 0, NULL))) {
        while ((e = g_dir_read_name(dir))) {
            char *child = g_build_filename(path, e, NULL);
            rm_rf(child);
            g_free(child);
        }
        g_dir_close(dir);
        g_rmdir(path);
    } else {
        g_unlink(path);
    }
}

/* Se llama al iniciar: borra temporales de sesiones anteriores. No se
 * borran al salir porque el visor externo puede seguir usándolos. */
void
attach_cleanup_stale(void)
{
    char       *base = g_build_filename(g_get_user_cache_dir(), "pelicanmail", NULL);
    GDir       *dir = g_dir_open(base, 0, NULL);
    const char *e;

    if (dir) {
        while ((e = g_dir_read_name(dir))) {
            if (g_str_has_prefix(e, "adjuntos-")) {
                char *child = g_build_filename(base, e, NULL);
                if (!session_tmpdir || strcmp(child, session_tmpdir) != 0)
                    rm_rf(child);
                g_free(child);
            }
        }
        g_dir_close(dir);
    }
    g_free(base);
}
