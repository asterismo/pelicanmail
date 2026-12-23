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
#include <fontconfig/fontconfig.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include "mainwin.h"
#include "tbstyle.h"
#include "attach.h"
#include "account.h"
#include "single.h"
#include "backup.h"
#include <unistd.h>
#include <errno.h>
#include "i18n.h"

#ifndef DATADIR
#define DATADIR "/usr/local/share"
#endif

/* Emojis: si ninguna fuente instalada los tiene, Pango dibuja cajitas con
 * el código. En ese caso se suma, solo para PelicanMail, la fuente Noto
 * Emoji (monocroma, licencia OFL) que viene con el programa. Si el sistema
 * ya tiene una (p. ej. Noto Color Emoji) se usa esa. */
static void
emoji_font_init(void)
{
    static const char *dirs[] = { "data/fonts", DATADIR "/pelicanmail/fonts" };
    FcPattern *pat;
    FcCharSet *cs;
    FcObjectSet *os;
    FcFontSet *fs;
    gboolean   have;
    guint      i;

    if (!FcInit())
        return;
    pat = FcPatternCreate();
    cs = FcCharSetCreate();
    FcCharSetAddChar(cs, 0x1F600);   /* 😀 */
    FcCharSetAddChar(cs, 0x1F4DA);   /* 📚 */
    FcPatternAddCharSet(pat, FC_CHARSET, cs);
    os = FcObjectSetBuild(FC_FAMILY, NULL);
    fs = FcFontList(NULL, pat, os);
    have = fs && fs->nfont > 0;
    if (fs)
        FcFontSetDestroy(fs);
    FcObjectSetDestroy(os);
    FcCharSetDestroy(cs);
    FcPatternDestroy(pat);
    if (have)
        return;
    for (i = 0; i < G_N_ELEMENTS(dirs); i++) {
        char *f = g_build_filename(dirs[i], "NotoEmoji-Regular.ttf", NULL);
        gboolean ok = g_file_test(f, G_FILE_TEST_EXISTS) &&
                      FcConfigAppFontAddFile(NULL, (const FcChar8 *) f);
        g_free(f);
        if (ok)
            return;
    }
}

/* Otra vez se abrió PelicanMail: esta ventana al frente, y lo que se
 * haya pedido abrir */
static void
on_second_start(char **args, gpointer data)
{
    MainWin *mw = data;
    if (args[0] && !args[1] && g_file_test(args[0], G_FILE_TEST_IS_DIR))
        mainwin_set_root(mw, args[0]);
    else if (args[0])
        mainwin_add_files(mw, args);
    mainwin_present(mw);
}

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

#ifdef __GLIBC__
    /* Memoria: glibc le da a cada hilo su propia «arena» y, con los
     * mensajes grandes que se leen al sincronizar, la memoria queda
     * fragmentada y no vuelve al sistema. Con dos arenas y bloques grandes
     * en mmap (que se devuelven al liberarlos), después de abrir carpetas
     * de 36 mil mensajes queda menos de la mitad ocupada. Medido en
     * Xvfb: 36 MB → 12 MB al volver a la Entrada. */
    mallopt(M_ARENA_MAX, 2);
    mallopt(M_MMAP_THRESHOLD, 64 * 1024);
    mallopt(M_TRIM_THRESHOLD, 64 * 1024);
#endif

    setlocale(LC_ALL, "");
    /* sin instalar (./pelicanmail desde el código) usa las traducciones de ./locale */
    if (g_file_test("locale/es/LC_MESSAGES/pelicanmail.mo", G_FILE_TEST_EXISTS) &&
        !g_file_test(LOCALEDIR "/es/LC_MESSAGES/pelicanmail.mo", G_FILE_TEST_EXISTS))
        bindtextdomain(GETTEXT_PACKAGE, "locale");
    else
        bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    emoji_font_init();   /* antes de que Pango cargue las fuentes */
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

    /* ¿ya hay uno abierto? entonces que se muestre ese */
    if (!g_getenv("PELICANMAIL_OTRA_VENTANA") && single_instance_forward(argc, argv))
        return 0;

    accounts_load();
    mw = mainwin_new();
    single_instance_listen(on_second_start, mw);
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
    if (backup_finish()) {
        /* se importó un respaldo: volver a arrancar con los datos nuevos */
        /* la ruta real (no /proc/self/exe: el proceso se llamaría «exe») */
        char *self = g_file_read_link("/proc/self/exe", NULL);
        if (self)
            execv(self, argv);
        execvp(argv[0], argv);
        g_printerr("PelicanMail: no se pudo volver a arrancar: %s\n", g_strerror(errno));
    }
    return 0;
}
