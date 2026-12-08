/* i18n.h - traducciones con gettext
 *
 * Los textos del código están en inglés; el español y los demás idiomas
 * están en po/. */
#ifndef PELICAN_I18N_H
#define PELICAN_I18N_H

#include <libintl.h>

#define GETTEXT_PACKAGE "pelicanmail"
#define _(s)  gettext(s)
#define N_(s) (s)

#ifndef LOCALEDIR
#define LOCALEDIR "/usr/local/share/locale"
#endif

#endif
