/* tbstyle.h - la barra de herramientas, normal o compacta (igual en toda la familia) */
#ifndef TBSTYLE_H
#define TBSTYLE_H

#include <gtk/gtk.h>
#include <gdk/gdkkeysyms.h>

/* Ctrl+Alt+H: el mismo atajo en todos los programas */
#define TBSTYLE_KEY   GDK_KEY_h
#define TBSTYLE_MODS  (GDK_CONTROL_MASK | GDK_MOD1_MASK)
#define TBSTYLE_ACCEL "<control><alt>H"

void       tbstyle_init(const char *app);      /* lee ~/.config/APP/barra.ini */
gboolean   tbstyle_compact(void);
void       tbstyle_set(gboolean compact);      /* aplica a todas las barras y guarda */
void       tbstyle_add(GtkWidget *toolbar);    /* después de llenarla */
void       tbstyle_watch(gpointer toggle);     /* GtkCheckMenuItem o GtkToggleAction */
void       tbstyle_icon_only(GtkToolItem *item); /* sin el nombre abajo, también en la normal */
GtkWidget *tbstyle_menu_item(GtkAccelGroup *accel);

#endif
