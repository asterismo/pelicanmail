/* localstore.c - guardar mensajes en carpetas locales
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include "localstore.h"

static guint counter;
G_LOCK_DEFINE_STATIC(counter);   /* se usa también desde los hilos de las cuentas */

gboolean
local_is_maildir(const char *dir)
{
    char    *cur = g_build_filename(dir, "cur", NULL);
    char    *nw = g_build_filename(dir, "new", NULL);
    gboolean r = g_file_test(cur, G_FILE_TEST_IS_DIR) && g_file_test(nw, G_FILE_TEST_IS_DIR);
    g_free(cur);
    g_free(nw);
    return r;
}

static gboolean
is_number(const char *s)
{
    if (!*s)
        return FALSE;
    for (; *s; s++)
        if (!g_ascii_isdigit(*s))
            return FALSE;
    return TRUE;
}

static guint
next_counter(void)
{
    guint n;
    G_LOCK(counter);
    n = ++counter;
    G_UNLOCK(counter);
    return n;
}

/* Nombre libre en 'destdir' según el tipo de carpeta. 'base' (nombre del
 * original) solo se usa en carpetas de .eml. */
static char *
dest_path(const char *destdir, const char *base, const char *maildir_flags)
{
    char *dst = NULL;

    if (local_is_maildir(destdir)) {
        char *name = g_strdup_printf("%" G_GINT64_FORMAT ".P%dQ%u.pelicanmail:2,%s",
                                     g_get_real_time() / G_USEC_PER_SEC, (int) getpid(),
                                     next_counter(), maildir_flags ? maildir_flags : "S");
        dst = g_build_filename(destdir, "cur", name, NULL);
        g_free(name);
    } else {
        GDir       *d = g_dir_open(destdir, 0, NULL);
        const char *e;
        gulong      max = 0;
        gboolean    eml = FALSE;
        while (d && (e = g_dir_read_name(d))) {
            if (is_number(e))
                max = MAX(max, strtoul(e, NULL, 10));
            else if (g_str_has_suffix(e, ".eml"))
                eml = TRUE;
        }
        if (d)
            g_dir_close(d);
        if (eml && !max) {
            char *name = base && g_str_has_suffix(base, ".eml")
                         ? g_strdup(base)
                         : g_strdup_printf("%s.eml", base ? base : "mensaje");
            dst = g_build_filename(destdir, name, NULL);
            while (g_file_test(dst, G_FILE_TEST_EXISTS)) {
                char *n2 = g_strdup_printf("%u-%s", next_counter(), name);
                g_free(dst);
                dst = g_build_filename(destdir, n2, NULL);
                g_free(n2);
            }
            g_free(name);
        } else {
            char num[24];
            /* MH: el siguiente número libre */
            do {
                g_snprintf(num, sizeof num, "%lu", ++max);
                g_free(dst);
                dst = g_build_filename(destdir, num, NULL);
            } while (g_file_test(dst, G_FILE_TEST_EXISTS));
        }
    }
    return dst;
}

char *
local_store_file(const char *src, const char *destdir, gboolean move)
{
    const char *fl = strstr(src, ":2,");
    char       *base = g_path_get_basename(src);
    char       *dst = dest_path(destdir, base, fl ? fl + 3 : "S");
    gboolean    ok;

    g_free(base);
    if (move) {
        ok = g_rename(src, dst) == 0;
    } else {
        char  *buf;
        gsize  len;
        ok = g_file_get_contents(src, &buf, &len, NULL) &&
             g_file_set_contents(dst, buf, len, NULL);
        if (ok)
            g_free(buf);
    }
    if (!ok)
        g_clear_pointer(&dst, g_free);
    return dst;
}

char *
local_store_bytes(const char *destdir, GBytes *data, const char *maildir_flags)
{
    char       *dst = dest_path(destdir, NULL, maildir_flags);
    gsize       len;
    const char *buf = g_bytes_get_data(data, &len);

    if (!g_file_set_contents(dst, buf, len, NULL))
        g_clear_pointer(&dst, g_free);
    return dst;
}
