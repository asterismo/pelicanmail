/* icons.h - íconos propios en pixel art (16x16)
 * PelicanMail - GPLv3 o posterior */
#ifndef PELICANMAIL_ICONS_H
#define PELICANMAIL_ICONS_H

#include <gdk-pixbuf/gdk-pixbuf.h>

typedef enum { ICON_ATTACH, ICON_LOCK, ICON_SEAL, ICON_ONLINE, ICON_OFFLINE,
               ICON_CONTACT, ICON_CONTACT_ADD, ICON_GROUP, ICON_N } IconKind;

/* Pixbuf compartido: no liberarlo */
GdkPixbuf *icon_get(IconKind k);

#endif
