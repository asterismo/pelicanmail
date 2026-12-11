/* single.h - una sola ventana de PelicanMail por sesión
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_SINGLE_H
#define PELICANMAIL_SINGLE_H

#include <glib.h>

/* Lo que recibe la instancia que ya estaba abierta: los argumentos de la
 * nueva (rutas absolutas; ninguno = solo traer la ventana al frente) */
typedef void (*SingleFunc)(char **args, gpointer data);

/* Si ya hay un PelicanMail abierto en esta pantalla, le pasa los argumentos
 * y devuelve TRUE: entonces hay que salir. Si no, empieza a escuchar. */
gboolean single_instance_forward(int argc, char **argv);
void     single_instance_listen(SingleFunc f, gpointer data);

#endif
