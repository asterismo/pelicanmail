/* undo.c - deshacer y rehacer en campos de texto (ver undo.h)
 *
 * Cada cambio es una operación (insertar o borrar un texto en una
 * posición, contada en caracteres). Las operaciones se juntan en grupos:
 * un grupo es lo que se deshace con un Ctrl+Z.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <gdk/gdkkeysyms.h>
#include "undo.h"

#define MAX_GROUPS 1000   /* lo más viejo se descarta */

typedef struct {
    gboolean insert;
    gint     pos;          /* en caracteres */
    gint     len;          /* en caracteres */
    char    *text;
} Op;

typedef struct {
    GPtrArray *ops;        /* de Op* */
    gboolean   typed;      /* un solo carácter escrito o borrado: se puede unir */
} Group;

typedef struct {
    GtkWidget *w;
    gboolean   is_text;    /* GtkTextView (si no, GtkEntry) */
    GQueue    *undo, *redo; /* de Group*; la cabeza es lo más reciente */
    Group     *pending;    /* dentro de una acción del usuario del buffer */
    gint       ua_depth;
    gboolean   busy;       /* estamos deshaciendo: no registrar */
    gboolean   closed;     /* no unir lo próximo con el último grupo */
} Undo;

static void
op_free(gpointer p)
{
    Op *o = p;
    g_free(o->text);
    g_free(o);
}

static Group *
group_new(void)
{
    Group *g = g_new0(Group, 1);
    g->ops = g_ptr_array_new_with_free_func(op_free);
    return g;
}

static void
group_free(gpointer p)
{
    Group *g = p;
    g_ptr_array_free(g->ops, TRUE);
    g_free(g);
}

static void
clear_queue(GQueue *q)
{
    Group *g;
    while ((g = g_queue_pop_head(q)))
        group_free(g);
}

static void
undo_free(gpointer p)
{
    Undo *u = p;
    clear_queue(u->undo);
    clear_queue(u->redo);
    g_queue_free(u->undo);
    g_queue_free(u->redo);
    if (u->pending)
        group_free(u->pending);
    g_free(u);
}

static gboolean
is_space(const char *s)
{
    return *s == ' ' || *s == '\t' || *s == '\n' || *s == '\r';
}

/* último carácter del texto */
static const char *
last_char(const char *s)
{
    const char *e = s + strlen(s);
    return e > s ? g_utf8_prev_char(e) : s;
}

/* intenta sumar el grupo g (de una sola operación) al último */
static gboolean
try_merge(Undo *u, Group *g)
{
    Group *prev = g_queue_peek_head(u->undo);
    Op    *a, *b;
    char  *t;

    if (u->closed || !prev || !prev->typed || !g->typed)
        return FALSE;
    a = g_ptr_array_index(prev->ops, 0);
    b = g_ptr_array_index(g->ops, 0);
    if (a->insert != b->insert)
        return FALSE;
    if (a->insert) {
        if (b->pos != a->pos + a->len)
            return FALSE;
        /* una palabra con su espacio es un paso: «hola », «mundo» */
        if (is_space(last_char(a->text)) && !is_space(b->text))
            return FALSE;
        t = g_strconcat(a->text, b->text, NULL);
    } else if (b->pos + b->len == a->pos) {          /* Retroceso */
        t = g_strconcat(b->text, a->text, NULL);
        a->pos = b->pos;
    } else if (b->pos == a->pos) {                    /* Supr */
        t = g_strconcat(a->text, b->text, NULL);
    } else {
        return FALSE;
    }
    g_free(a->text);
    a->text = t;
    a->len += b->len;
    return TRUE;
}

static void
push_group(Undo *u, Group *g)
{
    if (!g->ops->len) {
        group_free(g);
        return;
    }
    if (g->ops->len == 1) {
        Op *o = g_ptr_array_index(g->ops, 0);
        g->typed = o->len == 1;
    }
    clear_queue(u->redo);
    if (try_merge(u, g)) {
        group_free(g);
    } else {
        g_queue_push_head(u->undo, g);
        while (g_queue_get_length(u->undo) > MAX_GROUPS)
            group_free(g_queue_pop_tail(u->undo));
    }
    u->closed = FALSE;
}

static void
record(Undo *u, gboolean insert, gint pos, gint len, const char *text)
{
    Op *o;

    if (u->busy || len <= 0)
        return;
    o = g_new0(Op, 1);
    o->insert = insert;
    o->pos = pos;
    o->len = len;
    o->text = g_strdup(text);
    if (u->ua_depth > 0) {
        if (!u->pending)
            u->pending = group_new();
        g_ptr_array_add(u->pending->ops, o);
    } else {
        Group *g = group_new();
        g_ptr_array_add(g->ops, o);
        push_group(u, g);
    }
}

/* ---------- señales del GtkTextBuffer ---------- */

static void
on_buf_insert(GtkTextBuffer *b, GtkTextIter *loc, gchar *text, gint len, gpointer data)
{
    Undo *u = data;
    char *t = g_strndup(text, len);
    (void)b;
    record(u, TRUE, gtk_text_iter_get_offset(loc), g_utf8_strlen(t, -1), t);
    g_free(t);
}

static void
on_buf_delete(GtkTextBuffer *b, GtkTextIter *start, GtkTextIter *end, gpointer data)
{
    Undo       *u = data;
    GtkTextIter s = *start, e = *end;
    char       *t;

    gtk_text_iter_order(&s, &e);
    t = gtk_text_buffer_get_text(b, &s, &e, TRUE);
    record(u, FALSE, gtk_text_iter_get_offset(&s),
           gtk_text_iter_get_offset(&e) - gtk_text_iter_get_offset(&s), t);
    g_free(t);
}

static void
on_begin_ua(GtkTextBuffer *b, gpointer data)
{
    Undo *u = data;
    (void)b;
    if (!u->busy)
        u->ua_depth++;
}

static void
on_end_ua(GtkTextBuffer *b, gpointer data)
{
    Undo *u = data;
    (void)b;
    if (u->busy || u->ua_depth <= 0)
        return;
    if (--u->ua_depth == 0 && u->pending) {
        Group *g = u->pending;
        u->pending = NULL;
        push_group(u, g);
    }
}

/* si el cursor salta a otro lado, lo próximo que se escriba es otro paso */
static void
on_mark_set(GtkTextBuffer *b, GtkTextIter *loc, GtkTextMark *m, gpointer data)
{
    Undo *u = data;
    Group *g;
    Op    *o;
    gint   at;

    if (u->busy || u->ua_depth > 0 || m != gtk_text_buffer_get_insert(b))
        return;
    g = g_queue_peek_head(u->undo);
    if (!g || !g->typed)
        return;
    o = g_ptr_array_index(g->ops, 0);
    at = gtk_text_iter_get_offset(loc);
    if (at != (o->insert ? o->pos + o->len : o->pos))
        u->closed = TRUE;
}

/* ---------- señales del GtkEntry ---------- */

static void
on_ed_insert(GtkEditable *ed, gchar *text, gint len, gint *pos, gpointer data)
{
    Undo *u = data;
    char *t = len < 0 ? g_strdup(text) : g_strndup(text, len);
    (void)ed;
    record(u, TRUE, *pos, g_utf8_strlen(t, -1), t);
    g_free(t);
}

static void
on_ed_delete(GtkEditable *ed, gint start, gint end, gpointer data)
{
    Undo *u = data;
    char *t;

    if (end < 0)
        end = g_utf8_strlen(gtk_entry_get_text(GTK_ENTRY(ed)), -1);
    if (end < start) {
        gint x = start;
        start = end;
        end = x;
    }
    t = gtk_editable_get_chars(ed, start, end);
    record(u, FALSE, start, end - start, t);
    g_free(t);
}

/* ---------- aplicar ---------- */

static void
apply(Undo *u, const Op *o, gboolean do_insert)
{
    if (u->is_text) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(u->w));
        GtkTextIter    s, e;
        gtk_text_buffer_get_iter_at_offset(b, &s, o->pos);
        if (do_insert) {
            gtk_text_buffer_insert(b, &s, o->text, -1);
        } else {
            gtk_text_buffer_get_iter_at_offset(b, &e, o->pos + o->len);
            gtk_text_buffer_delete(b, &s, &e);
        }
        gtk_text_buffer_get_iter_at_offset(b, &s, do_insert ? o->pos + o->len : o->pos);
        gtk_text_buffer_place_cursor(b, &s);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(u->w),
                                           gtk_text_buffer_get_insert(b));
    } else {
        GtkEditable *ed = GTK_EDITABLE(u->w);
        gint         p = o->pos;
        if (do_insert)
            gtk_editable_insert_text(ed, o->text, -1, &p);
        else
            gtk_editable_delete_text(ed, o->pos, o->pos + o->len);
        gtk_editable_set_position(ed, do_insert ? o->pos + o->len : o->pos);
    }
}

static Undo *
get(GtkWidget *w)
{
    return w ? g_object_get_data(G_OBJECT(w), "pm-undo") : NULL;
}

gboolean
undo_undo(GtkWidget *w)
{
    Undo  *u = get(w);
    Group *g;
    guint  i;

    if (!u || !(g = g_queue_pop_head(u->undo)))
        return FALSE;
    u->busy = TRUE;
    for (i = g->ops->len; i > 0; i--) {
        Op *o = g_ptr_array_index(g->ops, i - 1);
        apply(u, o, !o->insert);
    }
    u->busy = FALSE;
    g_queue_push_head(u->redo, g);
    u->closed = TRUE;
    return TRUE;
}

gboolean
undo_redo(GtkWidget *w)
{
    Undo  *u = get(w);
    Group *g;
    guint  i;

    if (!u || !(g = g_queue_pop_head(u->redo)))
        return FALSE;
    u->busy = TRUE;
    for (i = 0; i < g->ops->len; i++) {
        Op *o = g_ptr_array_index(g->ops, i);
        apply(u, o, o->insert);
    }
    u->busy = FALSE;
    g_queue_push_head(u->undo, g);
    u->closed = TRUE;
    return TRUE;
}

gboolean
undo_can_undo(GtkWidget *w)
{
    Undo *u = get(w);
    return u && !g_queue_is_empty(u->undo);
}

gboolean
undo_can_redo(GtkWidget *w)
{
    Undo *u = get(w);
    return u && !g_queue_is_empty(u->redo);
}

void
undo_reset(GtkWidget *w)
{
    Undo *u = get(w);
    if (!u)
        return;
    clear_queue(u->undo);
    clear_queue(u->redo);
    u->closed = TRUE;
}

/* ---------- teclado y menú ---------- */

static gboolean
on_key(GtkWidget *w, GdkEventKey *ev, gpointer data)
{
    guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
    (void)data;

    if (!(mods & GDK_CONTROL_MASK) || (mods & GDK_MOD1_MASK))
        return FALSE;
    switch (gdk_keyval_to_lower(ev->keyval)) {
    case GDK_z:
        if (mods & GDK_SHIFT_MASK)
            undo_redo(w);
        else
            undo_undo(w);
        return TRUE;
    case GDK_y:
        undo_redo(w);
        return TRUE;
    }
    return FALSE;
}

static void
on_menu_undo(GtkMenuItem *mi, gpointer w)
{
    (void)mi;
    undo_undo(w);
}

static void
on_menu_redo(GtkMenuItem *mi, gpointer w)
{
    (void)mi;
    undo_redo(w);
}

static void
on_popup(GtkWidget *w, GtkMenu *menu, gpointer data)
{
    GtkWidget *mi;
    (void)data;

    mi = gtk_separator_menu_item_new();
    gtk_widget_show(mi);
    gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), mi);

    mi = gtk_image_menu_item_new_from_stock(GTK_STOCK_REDO, NULL);
    gtk_widget_set_sensitive(mi, undo_can_redo(w));
    g_signal_connect(mi, "activate", G_CALLBACK(on_menu_redo), w);
    gtk_widget_show(mi);
    gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), mi);

    mi = gtk_image_menu_item_new_from_stock(GTK_STOCK_UNDO, NULL);
    gtk_widget_set_sensitive(mi, undo_can_undo(w));
    g_signal_connect(mi, "activate", G_CALLBACK(on_menu_undo), w);
    gtk_widget_show(mi);
    gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), mi);
}

static void
on_destroy(GtkWidget *w, gpointer data)
{
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
    g_signal_handlers_disconnect_matched(b, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, data);
}

void
undo_attach(GtkWidget *w)
{
    Undo *u;

    if (get(w))
        return;
    u = g_new0(Undo, 1);
    u->w = w;
    u->is_text = GTK_IS_TEXT_VIEW(w);
    u->undo = g_queue_new();
    u->redo = g_queue_new();
    g_object_set_data_full(G_OBJECT(w), "pm-undo", u, undo_free);

    if (u->is_text) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
        /* antes del manejador por omisión, para ver el texto que se borra */
        g_signal_connect(b, "insert-text", G_CALLBACK(on_buf_insert), u);
        g_signal_connect(b, "delete-range", G_CALLBACK(on_buf_delete), u);
        g_signal_connect(b, "begin-user-action", G_CALLBACK(on_begin_ua), u);
        g_signal_connect(b, "end-user-action", G_CALLBACK(on_end_ua), u);
        g_signal_connect(b, "mark-set", G_CALLBACK(on_mark_set), u);
        /* el buffer puede vivir más que la vista: desconectar al cerrar */
        g_signal_connect(w, "destroy", G_CALLBACK(on_destroy), u);
    } else {
        g_signal_connect(w, "insert-text", G_CALLBACK(on_ed_insert), u);
        g_signal_connect(w, "delete-text", G_CALLBACK(on_ed_delete), u);
    }
    g_signal_connect(w, "key-press-event", G_CALLBACK(on_key), NULL);
    g_signal_connect(w, "populate-popup", G_CALLBACK(on_popup), NULL);
}
