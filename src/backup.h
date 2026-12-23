/* backup.h - exportar e importar todo PelicanMail (para mudarse de PC)
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_BACKUP_H
#define PELICANMAIL_BACKUP_H

#include <gtk/gtk.h>

/* Archivo → Exportar todo… */
void     backup_export(GtkWindow *parent);

/* Archivo → Importar… Si el usuario acepta, deja el respaldo listo y
 * llama a quit(data): al salir, main() pone los datos nuevos en su lugar
 * (backup_finish) y vuelve a arrancar el programa. */
void     backup_import(GtkWindow *parent, void (*quit)(gpointer), gpointer data);

/* Desde main(), después de gtk_main(): TRUE si se importó algo y hay que
 * volver a arrancar */
gboolean backup_finish(void);

#endif
