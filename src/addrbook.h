/* addrbook.h - libreta de direcciones
 *
 * Dos clases de direcciones:
 *  - conocidas: se juntan solas de los mensajes recibidos y enviados
 *    (~/.local/share/pelicanmail/direcciones, una «Nombre <dirección>»
 *    por línea). Sirven para completar al escribir.
 *  - la libreta: contactos y grupos que el usuario agregó o editó
 *    (~/.local/share/pelicanmail/libreta).
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_ADDRBOOK_H
#define PELICANMAIL_ADDRBOOK_H

#include <gtk/gtk.h>
#include <gmime/gmime.h>

void        addrbook_init(void);
void        addrbook_flush(void);                /* guarda lo pendiente (al salir) */

/* Aprender direcciones conocidas (no las propias ni las inválidas) */
void        addrbook_learn(const char *name, const char *email);
void        addrbook_learn_list(InternetAddressList *l);

/* Contactos */
gboolean    addrbook_has(const char *email);
const char *addrbook_name_for(const char *email);   /* nombre en la libreta o NULL */
void        addrbook_set_contact(const char *old_email, const char *name, const char *email);
void        addrbook_remove_contact(const char *email);

/* Diálogo «Agregar a la libreta»: dirección cargada, cursor en el nombre.
 * Devuelve TRUE si se agregó. */
gboolean    addrbook_add_dialog(GtkWindow *parent, const char *name, const char *email);

/* Autocompletar en un campo de direcciones (Para, Cc, Cco): grupos,
 * contactos y direcciones conocidas, cada uno con su ícono */
void        addrbook_attach_completion(GtkWidget *entry);

/* Ventana de la libreta. Si 'pick' no es NULL (desde la redacción), se
 * agregan botones Para / Cc / Cco que llaman a pick(field, direcciones). */
typedef enum { AB_TO, AB_CC, AB_BCC } AbField;
typedef void (*AbPickFunc)(AbField field, const char *addresses, gpointer data);
typedef void (*AbWriteFunc)(const char *addresses, gpointer data);
void        addrbook_window(GtkWindow *parent, AbPickFunc pick, gpointer pick_data);
/* Lo que hace «Escribir» en la ventana abierta desde la principal */
void        addrbook_set_write_func(AbWriteFunc f, gpointer data);

/* Se llama cuando cambia la libreta (para refrescar los botones «+») */
typedef void (*AbChangedFunc)(gpointer data);
guint       addrbook_connect_changed(AbChangedFunc f, gpointer data);
void        addrbook_disconnect_changed(guint id);

#endif
