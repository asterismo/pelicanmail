/* accountdlg.h - asistente de nueva cuenta y diálogo de cuentas
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_ACCOUNTDLG_H
#define PELICANMAIL_ACCOUNTDLG_H

#include <gtk/gtk.h>
#include "account.h"

typedef void (*AccountsChangedFunc)(gpointer data);

/* Asistente paso a paso. Devuelve la cuenta creada (ya agregada y
 * guardada) o NULL si se canceló. */
Account *account_wizard_run(GtkWindow *parent);

/* Editor de una cuenta con pestañas. TRUE si se guardaron cambios. */
gboolean account_edit_run(GtkWindow *parent, Account *a);

/* Lista de cuentas: agregar, editar, eliminar, predeterminada */
void     accounts_dialog_run(GtkWindow *parent, AccountsChangedFunc cb, gpointer data);

#endif
