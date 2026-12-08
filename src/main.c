/* main.c - PelicanMail: cliente de correo en GTK2
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 *
 * Este programa es software libre: podés redistribuirlo y/o modificarlo
 * bajo los términos de la Licencia Pública General GNU publicada por la
 * Free Software Foundation, versión 3 o (a tu elección) cualquier
 * versión posterior. Se distribuye SIN NINGUNA GARANTÍA. Ver COPYING.
 */
#include <locale.h>
#include <gtk/gtk.h>
#include <gmime/gmime.h>
#include "mainwin.h"
#include "tbstyle.h"
#include "attach.h"
#include "account.h"
#include "i18n.h"

#ifndef DATADIR
#define DATADIR "/usr/local/share"
#endif

static void
usage(const char *prog)
{
    g_print(_("Usage: %s [FOLDER | MESSAGE.eml ...]\n\n  FOLDER        "
              "mail folder (Maildir or with .eml files)\n  MESSAGE.eml   "
              "one or more single messages\n\nWithout arguments it opens "
              "~/Mail if it exists.\n"), prog);
}

int
main(int argc, char **argv)
{
    MainWin *mw;
    char    *def;

    setlocale(LC_ALL, "");
    /* sin instalar (./pelicanmail desde el código) usa las traducciones de ./locale */
    if (g_file_test("locale/es/LC_MESSAGES/pelicanmail.mo", G_FILE_TEST_EXISTS) &&
        !g_file_test(LOCALEDIR "/es/LC_MESSAGES/pelicanmail.mo", G_FILE_TEST_EXISTS))
        bindtextdomain(GETTEXT_PACKAGE, "locale");
    else
        bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    gtk_init(&argc, &argv);
    tbstyle_init("pelicanmail");   /* barra normal o compacta */
    g_mime_init();
    g_set_application_name("PelicanMail");
    attach_cleanup_stale();

    /* Ícono: el instalado, o el de ./data/icons si se ejecuta sin instalar */
    gtk_icon_theme_append_search_path(gtk_icon_theme_get_default(), DATADIR "/icons");
    gtk_icon_theme_append_search_path(gtk_icon_theme_get_default(), "data/icons");
    gtk_window_set_default_icon_name("pelicanmail");

    if (argc > 1 && (g_str_equal(argv[1], "-h") || g_str_equal(argv[1], "--help"))) {
        usage(argv[0]);
        return 0;
    }

    accounts_load();
    mw = mainwin_new();
    mainwin_refresh_accounts(mw);   /* las cuentas arriba del árbol */

    if (argc == 2 && g_file_test(argv[1], G_FILE_TEST_IS_DIR)) {
        mainwin_set_root(mw, argv[1]);
    } else if (argc > 1) {
        mainwin_add_files(mw, argv + 1);
    } else {
        def = g_build_filename(g_get_home_dir(), "Mail", NULL);
        if (g_file_test(def, G_FILE_TEST_IS_DIR))
            mainwin_set_root(mw, def);
        g_free(def);
    }

    mainwin_first_run(mw);
    mainwin_start_sync(mw);         /* conectar las cuentas IMAP */
    gtk_main();
    g_mime_shutdown();
    return 0;
}
