/* icons.h - íconos propios en pixel art (16x16)
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_ICONS_H
#define PELICANMAIL_ICONS_H

#include <gdk-pixbuf/gdk-pixbuf.h>

typedef enum { ICON_ATTACH, ICON_LOCK, ICON_SEAL, ICON_ONLINE, ICON_OFFLINE,
               ICON_CONTACT, ICON_CONTACT_ADD, ICON_GROUP,
               /* árbol de carpetas */
               ICON_FOLDER, ICON_ACCOUNT, ICON_INBOX, ICON_SENT, ICON_QUEUE, ICON_JUNK,
               ICON_DRAFTS, ICON_TRASH,
               ICON_REPLIED, ICON_N } IconKind;

/* Pixbuf compartido: no liberarlo */
GdkPixbuf *icon_get(IconKind k);

#endif
