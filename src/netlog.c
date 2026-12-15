/* netlog.c - registro de conexiones (ver netlog.h)
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include "netlog.h"

#define MAX_LINES 5000   /* lo más viejo se descarta */
#define MAX_TEXT  300

static GMutex   lock;
static GQueue   lines = G_QUEUE_INIT;
static guint64  next_seq = 1;
static guint    idle_id;
static GPrivate who_key = G_PRIVATE_INIT(g_free);

typedef struct {
    guint  id;
    void (*func)(gpointer);
    gpointer data;
} Listener;

static GSList *listeners;   /* hilo principal */
static guint   next_listener = 1;

static void
line_free(NetLogLine *l)
{
    g_free(l->who);
    g_free(l->proto);
    g_free(l->text);
    g_free(l);
}

void
netlog_set_who(const char *who)
{
    g_private_replace(&who_key, g_strdup(who));
}

static gboolean
notify_idle(gpointer data)
{
    GSList *s, *copy;

    g_mutex_lock(&lock);
    idle_id = 0;
    g_mutex_unlock(&lock);
    copy = g_slist_copy(listeners);
    for (s = copy; s; s = s->next) {
        Listener *li = s->data;
        if (g_slist_find(listeners, li))   /* se puede desconectar en el medio */
            li->func(li->data);
    }
    g_slist_free(copy);
    return G_SOURCE_REMOVE;
}

/* Recorta a una línea imprimible de MAX_TEXT bytes como mucho (UTF-8 válido) */
static char *
clean(const char *s, gsize len)
{
    GString *g = g_string_sized_new(MIN(len, MAX_TEXT) + 8);
    gsize    i;

    for (i = 0; i < len && g->len < MAX_TEXT; i++) {
        char ch = s[i];
        if (ch == '\r' || ch == '\n')
            break;
        g_string_append_c(g, (ch == '\t' || (guchar) ch >= 0x20) ? ch : '?');
    }
    if (!g_utf8_validate(g->str, g->len, NULL)) {
        char *v = g_utf8_make_valid(g->str, g->len);
        g_string_assign(g, v);
        g_free(v);
    }
    if (i < len && g->len >= MAX_TEXT)
        g_string_append(g, "…");
    return g_string_free(g, FALSE);
}

static void
add(NetLogKind kind, const char *proto, char *text)
{
    NetLogLine *l = g_new0(NetLogLine, 1);
    const char *who = g_private_get(&who_key);

    l->time = g_get_real_time();
    l->kind = kind;
    l->who = g_strdup(who ? who : "");
    l->proto = g_strdup(proto ? proto : "");
    l->text = text;
    g_mutex_lock(&lock);
    l->seq = next_seq++;
    g_queue_push_tail(&lines, l);
    while (lines.length > MAX_LINES)
        line_free(g_queue_pop_head(&lines));
    if (!idle_id)
        idle_id = g_timeout_add(150, notify_idle, NULL);   /* agrupa ráfagas */
    g_mutex_unlock(&lock);
}

void
netlog(NetLogKind kind, const char *proto, const char *fmt, ...)
{
    va_list ap;
    char   *t, *c;

    va_start(ap, fmt);
    t = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    c = clean(t, strlen(t));
    g_free(t);
    add(kind, proto, c);
}

void
netlog_data(NetLogKind kind, const char *proto, const char *data, gsize len)
{
    const char *nl = memchr(data, '\n', len);
    char       *first = clean(data, len);

    /* más de una línea con algo después: se avisa el tamaño, no el contenido */
    if (nl && (gsize) (nl - data) + 1 < len) {
        char *t = g_strdup_printf("%s  [+%" G_GSIZE_FORMAT " bytes]", first,
                                  len - (nl - data) - 1);
        g_free(first);
        first = t;
    }
    add(kind, proto, first);
}

void
netlog_foreach(guint64 after, void (*func)(const NetLogLine *l, gpointer data), gpointer data)
{
    GList *it;
    GPtrArray *copy = g_ptr_array_new();
    guint  i;

    /* copia de los punteros bajo el candado; el recorrido es en el hilo
     * principal, el único que descarta líneas además de add(), así que se
     * duplican para no leer algo liberado */
    g_mutex_lock(&lock);
    for (it = lines.tail; it && ((NetLogLine *) it->data)->seq > after; it = it->prev)
        ;
    for (it = it ? it->next : lines.head; it; it = it->next) {
        NetLogLine *o = it->data, *l = g_new(NetLogLine, 1);
        *l = *o;
        l->who = g_strdup(o->who);
        l->proto = g_strdup(o->proto);
        l->text = g_strdup(o->text);
        g_ptr_array_add(copy, l);
    }
    g_mutex_unlock(&lock);
    for (i = 0; i < copy->len; i++) {
        func(copy->pdata[i], data);
        line_free(copy->pdata[i]);
    }
    g_ptr_array_free(copy, TRUE);
}

void
netlog_clear(void)
{
    g_mutex_lock(&lock);
    g_queue_clear_full(&lines, (GDestroyNotify) line_free);
    g_mutex_unlock(&lock);
}

guint
netlog_connect(void (*func)(gpointer data), gpointer data)
{
    Listener *li = g_new(Listener, 1);
    li->id = next_listener++;
    li->func = func;
    li->data = data;
    listeners = g_slist_append(listeners, li);
    return li->id;
}

void
netlog_disconnect(guint id)
{
    GSList *s;
    for (s = listeners; s; s = s->next)
        if (((Listener *) s->data)->id == id) {
            g_free(s->data);
            listeners = g_slist_delete_link(listeners, s);
            return;
        }
}
