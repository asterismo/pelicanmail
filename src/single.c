/* single.c - una sola ventana de PelicanMail por sesión
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 *
 * Un socket Unix en $XDG_RUNTIME_DIR (o ~/.cache) por pantalla X. La
 * segunda instancia se conecta, manda sus argumentos separados por \0 y
 * termina; la primera trae su ventana al frente y abre lo que le pasaron.
 * Si el socket quedó de una sesión que se cerró mal, se borra y se usa de
 * nuevo.
 */
#include "single.h"

#include <gio/gio.h>
#include <gio/gunixsocketaddress.h>
#include <glib/gstdio.h>
#include <string.h>

static GSocketService *service;
static SingleFunc      on_args;
static gpointer        on_args_data;

static char *
socket_path(void)
{
    const char *disp = g_getenv("DISPLAY");
    char       *d = g_strdup(disp ? disp : "sin-pantalla"), *p, *name, *dir;
    for (p = d; *p; p++)
        if (!g_ascii_isalnum(*p))
            *p = '_';
    dir = g_build_filename(g_get_user_runtime_dir(), "pelicanmail", NULL);
    g_mkdir_with_parents(dir, 0700);
    name = g_strdup_printf("instancia-%s", d);
    p = g_build_filename(dir, name, NULL);
    g_free(name);
    g_free(dir);
    g_free(d);
    return p;
}

gboolean
single_instance_forward(int argc, char **argv)
{
    char               *path = socket_path();
    GSocketClient      *cl = g_socket_client_new();
    GSocketAddress     *addr = g_unix_socket_address_new(path);
    GSocketConnection  *conn;
    GString            *msg;
    int                 i;

    conn = g_socket_client_connect(cl, G_SOCKET_CONNECTABLE(addr), NULL, NULL);
    g_object_unref(addr);
    g_object_unref(cl);
    g_free(path);
    if (!conn)
        return FALSE;   /* no hay otra (o el socket quedó viejo) */

    msg = g_string_new("PELICANMAIL1");
    msg = g_string_append_c(msg, '\0');
    for (i = 1; i < argc; i++) {
        char *abs = g_path_is_absolute(argv[i]) ? g_strdup(argv[i])
                                                : g_canonicalize_filename(argv[i], NULL);
        g_string_append_len(msg, abs, strlen(abs) + 1);
        g_free(abs);
    }
    g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(conn)),
                              msg->str, msg->len, NULL, NULL, NULL);
    g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
    g_object_unref(conn);
    g_string_free(msg, TRUE);
    return TRUE;
}

typedef struct {
    GSocketConnection *conn;
    GByteArray        *buf;
    guint8             chunk[4096];
} Incoming;

static void read_more(Incoming *in);

static void
on_read(GObject *src, GAsyncResult *res, gpointer data)
{
    Incoming *in = data;
    gssize    n = g_input_stream_read_finish(G_INPUT_STREAM(src), res, NULL);

    if (n > 0 && in->buf->len < 1024 * 1024) {
        g_byte_array_append(in->buf, in->chunk, n);
        read_more(in);
        return;
    }
    /* terminó: «PELICANMAIL1\0arg1\0arg2\0…» */
    if (in->buf->len >= 13 && !memcmp(in->buf->data, "PELICANMAIL1", 13)) {
        GPtrArray *args = g_ptr_array_new();
        guint      i = 13;
        while (i < in->buf->len) {
            const char *a = (const char *) in->buf->data + i;
            gsize       l = strnlen(a, in->buf->len - i);
            if (i + l >= in->buf->len)   /* sin el \0 final: se descarta */
                break;
            g_ptr_array_add(args, (gpointer) a);
            i += l + 1;
        }
        g_ptr_array_add(args, NULL);
        if (on_args)
            on_args((char **) args->pdata, on_args_data);
        g_ptr_array_free(args, TRUE);
    }
    g_byte_array_free(in->buf, TRUE);
    g_object_unref(in->conn);
    g_free(in);
}

static void
read_more(Incoming *in)
{
    g_input_stream_read_async(g_io_stream_get_input_stream(G_IO_STREAM(in->conn)),
                              in->chunk, sizeof in->chunk, G_PRIORITY_DEFAULT, NULL,
                              on_read, in);
}

static gboolean
on_incoming(GSocketService *s, GSocketConnection *conn, GObject *src, gpointer data)
{
    Incoming *in = g_new0(Incoming, 1);
    in->conn = g_object_ref(conn);
    in->buf = g_byte_array_new();
    read_more(in);
    return TRUE;
}

void
single_instance_listen(SingleFunc f, gpointer data)
{
    char           *path = socket_path();
    GSocketAddress *addr;

    on_args = f;
    on_args_data = data;
    g_unlink(path);   /* si quedó de antes: nadie respondió en él */
    addr = g_unix_socket_address_new(path);
    service = g_socket_service_new();
    if (g_socket_listener_add_address(G_SOCKET_LISTENER(service), addr,
                                      G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_DEFAULT,
                                      NULL, NULL, NULL)) {
        g_chmod(path, 0600);
        g_signal_connect(service, "incoming", G_CALLBACK(on_incoming), NULL);
        g_socket_service_start(service);
    } else {
        g_clear_object(&service);
    }
    g_object_unref(addr);
    g_free(path);
}
