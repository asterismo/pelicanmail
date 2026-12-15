/* bodyview.c - el cuerpo de un mensaje en una GtkTextView
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 *
 * GTK2 no tiene un motor web liviano, así que el HTML se dibuja «a mano»
 * en la misma vista de texto: alcanza para la mayoría de los correos
 * (boletines, avisos, mensajes con formato). Para verlo exacto está
 * «Abrir en el navegador».
 */
#include "bodyview.h"
#include "message.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <string.h>

static BodyMailtoFunc mailto_func;
static gpointer       mailto_data;

void
body_set_mailto_func(BodyMailtoFunc f, gpointer data)
{
    mailto_func = f;
    mailto_data = data;
}

/* ---------- estilos ---------- */

static GtkTextTag *
tag(GtkTextBuffer *buf, const char *name)
{
    return gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buf), name);
}

/* Sangría para citas y listas: se crean a medida que hacen falta */
static GtkTextTag *
level_tag(GtkTextBuffer *buf, const char *kind, int level)
{
    char        name[32];
    GtkTextTag *t;
    g_snprintf(name, sizeof name, "%s%d", kind, level);
    if ((t = tag(buf, name)))
        return t;
    if (!strcmp(kind, "cita"))
        return gtk_text_buffer_create_tag(buf, name, "left-margin", 8 + 16 * level,
                                          "foreground", level % 2 ? "#3D5F8F" : "#6B4E8A",
                                          NULL);
    return gtk_text_buffer_create_tag(buf, name, "left-margin", 8 + 20 * level, NULL);
}

static void
create_tags(GtkTextBuffer *buf)
{
    if (tag(buf, "enlace"))
        return;
    gtk_text_buffer_create_tag(buf, "enlace", "foreground", "#1A56B8",
                               "underline", PANGO_UNDERLINE_SINGLE, NULL);
    gtk_text_buffer_create_tag(buf, "b", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(buf, "i", "style", PANGO_STYLE_ITALIC, NULL);
    gtk_text_buffer_create_tag(buf, "u", "underline", PANGO_UNDERLINE_SINGLE, NULL);
    gtk_text_buffer_create_tag(buf, "s", "strikethrough", TRUE, NULL);
    gtk_text_buffer_create_tag(buf, "pre", "family", "Monospace", NULL);
    gtk_text_buffer_create_tag(buf, "chico", "scale", PANGO_SCALE_SMALL, NULL);
    gtk_text_buffer_create_tag(buf, "h1", "scale", PANGO_SCALE_XX_LARGE,
                               "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(buf, "h2", "scale", PANGO_SCALE_X_LARGE,
                               "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(buf, "h3", "scale", PANGO_SCALE_LARGE,
                               "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(buf, "gris", "foreground", "#777777",
                               "style", PANGO_STYLE_ITALIC, NULL);
}

/* ---------- enlaces: cursor, globo con la dirección y clic ---------- */

static const char *
url_at(GtkTextView *tv, gint wx, gint wy)
{
    GtkTextIter it;
    GSList     *tags, *l;
    const char *url = NULL;
    gint        bx, by;

    gtk_text_view_window_to_buffer_coords(tv, GTK_TEXT_WINDOW_WIDGET, wx, wy, &bx, &by);
    gtk_text_view_get_iter_at_location(tv, &it, bx, by);
    tags = gtk_text_iter_get_tags(&it);
    for (l = tags; l && !url; l = l->next)
        url = g_object_get_data(G_OBJECT(l->data), "url");
    g_slist_free(tags);
    return url;
}

static void
open_url(GtkWidget *w, const char *url, guint32 time)
{
    GError *err = NULL;
    char   *full;

    if (!g_ascii_strncasecmp(url, "mailto:", 7)) {
        if (mailto_func) {
            char *addr = g_uri_unescape_string(url + 7, NULL);
            char *q = addr ? strchr(addr, '?') : NULL;   /* sin ?subject=… */
            if (q)
                *q = '\0';
            mailto_func(addr ? addr : url + 7, mailto_data);
            g_free(addr);
            return;
        }
        full = g_strdup(url);
    } else if (!strstr(url, "://")) {
        full = g_strconcat("http://", url, NULL);   /* «www.algo.com» */
    } else {
        full = g_strdup(url);
    }
    if (!gtk_show_uri(gtk_widget_get_screen(w), full, time, &err)) {
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(w)),
                                              GTK_DIALOG_DESTROY_WITH_PARENT,
                                              GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                              _("Could not open %s"), full);
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", err->message);
        gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
        g_error_free(err);
    }
    g_free(full);
}

static gboolean
on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data)
{
    static GdkCursor *hand, *text;
    GdkWindow *win = gtk_text_view_get_window(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_TEXT);
    gboolean   over = url_at(GTK_TEXT_VIEW(w), ev->x, ev->y) != NULL;

    if (!hand) {
        hand = gdk_cursor_new(GDK_HAND2);
        text = gdk_cursor_new(GDK_XTERM);
    }
    if (win && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sobre-enlace")) != over) {
        gdk_window_set_cursor(win, over ? hand : text);
        g_object_set_data(G_OBJECT(w), "sobre-enlace", GINT_TO_POINTER(over));
    }
    return FALSE;
}

static gboolean
on_release(GtkWidget *w, GdkEventButton *ev, gpointer data)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
    GtkTextIter    a, b;
    const char    *url;

    if (ev->button != 1)
        return FALSE;
    /* si se estaba seleccionando texto, no es un clic en el enlace */
    if (gtk_text_buffer_get_selection_bounds(buf, &a, &b))
        return FALSE;
    url = url_at(GTK_TEXT_VIEW(w), ev->x, ev->y);
    if (url) {
        char *u = g_strdup(url);
        open_url(w, u, ev->time);
        g_free(u);
    }
    return FALSE;
}

/* Al pasar por un enlace se ve a dónde lleva (el texto puede decir otra
 * cosa: así se notan los engaños) */
static gboolean
on_query_tooltip(GtkWidget *w, gint x, gint y, gboolean kb, GtkTooltip *tip, gpointer data)
{
    const char *url = kb ? NULL : url_at(GTK_TEXT_VIEW(w), x, y);
    if (!url)
        return FALSE;
    gtk_tooltip_set_text(tip, url);
    return TRUE;
}

void
body_view_setup(GtkWidget *tv)
{
    create_tags(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)));
    gtk_widget_add_events(tv, GDK_POINTER_MOTION_MASK | GDK_BUTTON_RELEASE_MASK);
    g_signal_connect(tv, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    g_signal_connect(tv, "button-release-event", G_CALLBACK(on_release), NULL);
    gtk_widget_set_has_tooltip(tv, TRUE);
    g_signal_connect(tv, "query-tooltip", G_CALLBACK(on_query_tooltip), NULL);
}

/* Un enlace nuevo: el estilo común más una marca propia con su dirección */
static GtkTextTag *
link_tag(GtkTextBuffer *buf, const char *url)
{
    GtkTextTag *t = gtk_text_buffer_create_tag(buf, NULL, NULL);
    g_object_set_data_full(G_OBJECT(t), "url", g_strdup(url), g_free);
    return t;
}

/* ---------- texto plano ---------- */

static GRegex *
url_regex(void)
{
    static GRegex *re;
    if (!re)
        re = g_regex_new("(?:(?:https?|ftp)://|www\\.|mailto:)[^\\s<>\"]+"
                         "|[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}",
                         G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL);
    return re;
}

/* Sin la puntuación que suele seguir a una dirección en una oración */
static gint
trim_url(const char *s, gint start, gint end)
{
    while (end > start) {
        char c = s[end - 1];
        if (strchr(".,;:!?'\"", c))
            end--;
        else if (c == ')' && !memchr(s + start, '(', end - start))
            end--;
        else if (c == ']' && !memchr(s + start, '[', end - start))
            end--;
        else
            break;
    }
    return end;
}

void
body_show_text(GtkWidget *tv, const char *text)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
    GMatchInfo    *mi;
    GtkTextIter    a, b;
    const char    *p;
    gint           line;

    create_tags(buf);
    gtk_text_buffer_set_text(buf, text, -1);

    /* citas: «>» al principio de la línea (el nivel cambia el color) */
    for (line = 0, p = text; p && *p; line++) {
        const char *nl = strchr(p, '\n');
        int         depth = 0;
        const char *q = p;
        while (*q == '>' || (*q == ' ' && q[1] == '>')) {
            if (*q == '>')
                depth++;
            q++;
        }
        if (depth) {
            gtk_text_buffer_get_iter_at_line(buf, &a, line);
            b = a;
            if (!gtk_text_iter_ends_line(&b))
                gtk_text_iter_forward_to_line_end(&b);
            gtk_text_buffer_apply_tag(buf, level_tag(buf, "cita", MIN(depth, 4)), &a, &b);
        }
        p = nl ? nl + 1 : NULL;
    }

    /* enlaces */
    g_regex_match(url_regex(), text, 0, &mi);
    while (g_match_info_matches(mi)) {
        gint s, e;
        if (g_match_info_fetch_pos(mi, 0, &s, &e)) {
            e = trim_url(text, s, e);
            if (e > s) {
                char *u = g_strndup(text + s, e - s);
                char *url = (strchr(u, '@') && !strstr(u, "://") &&
                             g_ascii_strncasecmp(u, "mailto:", 7) &&
                             g_ascii_strncasecmp(u, "www.", 4))
                            ? g_strconcat("mailto:", u, NULL) : g_strdup(u);
                gtk_text_buffer_get_iter_at_offset(buf, &a, g_utf8_pointer_to_offset(text, text + s));
                gtk_text_buffer_get_iter_at_offset(buf, &b, g_utf8_pointer_to_offset(text, text + e));
                gtk_text_buffer_apply_tag(buf, tag(buf, "enlace"), &a, &b);
                gtk_text_buffer_apply_tag(buf, link_tag(buf, url), &a, &b);
                g_free(url);
                g_free(u);
            }
        }
        g_match_info_next(mi, NULL);
    }
    g_match_info_free(mi);
}

/* ---------- HTML ---------- */

typedef struct {
    GtkTextBuffer *buf;
    GtkWidget     *tv;
    GMimeObject   *root;
    int            maxw;           /* ancho máximo de las imágenes */
    int            bold, ital, under, strike, pre, small, head;
    int            quote, skip;
    GArray        *lists;          /* int: -1 viñetas, n: número siguiente */
    GPtrArray     *links;          /* GtkTextTag* (NULL: <a> sin dirección) */
    int            nl;             /* saltos de línea al final de lo escrito */
    gboolean       space;          /* hay un espacio pendiente */
    guint          remote;         /* imágenes de internet sin mostrar */
    gboolean       cell;           /* ya hubo una celda en esta fila */
} Html;

static void
put(Html *h, const char *s, gssize len, gboolean styled)
{
    GtkTextIter end;
    GtkTextTag *tags[16];
    int         n = 0, i;

    if (len < 0)
        len = strlen(s);
    if (!len)
        return;
    gtk_text_buffer_get_end_iter(h->buf, &end);
    if (styled) {
        if (h->bold)   tags[n++] = tag(h->buf, "b");
        if (h->ital)   tags[n++] = tag(h->buf, "i");
        if (h->under)  tags[n++] = tag(h->buf, "u");
        if (h->strike) tags[n++] = tag(h->buf, "s");
        if (h->pre)    tags[n++] = tag(h->buf, "pre");
        if (h->small)  tags[n++] = tag(h->buf, "chico");
        if (h->head)   tags[n++] = tag(h->buf, h->head == 1 ? "h1" : h->head == 2 ? "h2" : "h3");
        if (h->quote)  tags[n++] = level_tag(h->buf, "cita", MIN(h->quote, 4));
        else if (h->lists->len)
            tags[n++] = level_tag(h->buf, "sangria", MIN((int) h->lists->len, 6));
        for (i = (int) h->links->len - 1; i >= 0; i--)
            if (h->links->pdata[i]) {
                tags[n++] = tag(h->buf, "enlace");
                tags[n++] = h->links->pdata[i];
                break;
            }
    }
    {
        GtkTextMark *m = gtk_text_buffer_create_mark(h->buf, NULL, &end, TRUE);
        GtkTextIter  a;
        gtk_text_buffer_insert(h->buf, &end, s, len);
        gtk_text_buffer_get_iter_at_mark(h->buf, &a, m);
        for (i = 0; i < n; i++)
            gtk_text_buffer_apply_tag(h->buf, tags[i], &a, &end);
        gtk_text_buffer_delete_mark(h->buf, m);
    }
    for (i = len - 1; i >= 0 && s[i] == '\n'; i--)
        ;
    h->nl = (i < 0) ? h->nl + (int) len : (int) (len - 1 - i);
}

/* Que haya al menos n saltos de línea (párrafos: 2) */
static void
breaks(Html *h, int n)
{
    if (gtk_text_buffer_get_char_count(h->buf) == 0)
        return;   /* nada de renglones vacíos al principio */
    while (h->nl < n)
        put(h, "\n", 1, FALSE);
    h->space = FALSE;
}

/* Texto entre etiquetas: entidades y espacios como en un navegador */
static void
text_run(Html *h, const char *s, gsize len)
{
    GString *out = g_string_new(NULL);
    gsize    i;

    if (h->skip)
        return;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c == '&') {
            const char *semi = memchr(s + i, ';', MIN(len - i, 10));
            if (semi) {
                if (h->space && out->len == 0 && h->nl == 0)
                    put(h, " ", 1, FALSE);   /* el espacio antes, sin estilo */
                else if (h->space && out->len)
                    g_string_append_c(out, ' ');
                h->space = FALSE;
                msg_append_entity(out, s + i + 1, semi - (s + i) - 1);
                i = semi - s;
                continue;
            }
        }
        if (!h->pre && (c == ' ' || c == '\n' || c == '\t' || c == '\r')) {
            h->space = TRUE;
            continue;
        }
        if (c == '\r')
            continue;
        if (h->space) {
            if (out->len)
                g_string_append_c(out, ' ');
            else if (h->nl == 0)   /* el espacio antes de un enlace no se subraya */
                put(h, " ", 1, FALSE);
            h->space = FALSE;
        }
        g_string_append_c(out, c);
    }
    if (out->len)
        put(h, out->str, out->len, TRUE);
    g_string_free(out, TRUE);
}

/* Valor de un atributo («href», «src», «alt»), con las entidades */
static char *
attr(const char *t, gsize len, const char *name)
{
    gsize n = strlen(name), i;
    for (i = 0; i + n < len; i++) {
        if ((i == 0 || g_ascii_isspace(t[i - 1])) &&
            !g_ascii_strncasecmp(t + i, name, n)) {
            gsize j = i + n;
            while (j < len && g_ascii_isspace(t[j]))
                j++;
            if (j < len && t[j] == '=') {
                const char *v;
                gsize       vl = 0;
                GString    *out;
                gsize       k;
                j++;
                while (j < len && g_ascii_isspace(t[j]))
                    j++;
                if (j < len && (t[j] == '"' || t[j] == '\'')) {
                    char q = t[j++];
                    v = t + j;
                    while (j + vl < len && t[j + vl] != q)
                        vl++;
                } else {
                    v = t + j;
                    while (j + vl < len && !g_ascii_isspace(t[j + vl]) && t[j + vl] != '>')
                        vl++;
                }
                out = g_string_new(NULL);
                for (k = 0; k < vl; k++) {
                    const char *semi = v[k] == '&' ? memchr(v + k, ';', MIN(vl - k, 10)) : NULL;
                    if (semi) {
                        msg_append_entity(out, v + k + 1, semi - (v + k) - 1);
                        k = semi - v;
                    } else {
                        g_string_append_c(out, v[k]);
                    }
                }
                return g_strstrip(g_string_free(out, FALSE));
            }
        }
    }
    return NULL;
}

static gboolean
is(const char *t, gsize len, const char *name)
{
    gsize n = strlen(name);
    return len >= n && !g_ascii_strncasecmp(t, name, n) &&
           (len == n || g_ascii_isspace(t[n]) || t[n] == '/' || t[n] == '>');
}

static GdkPixbuf *
load_image(Html *h, const char *src)
{
    GBytes          *bytes = NULL;
    GdkPixbufLoader *l;
    GdkPixbuf       *pix = NULL;

    if (!g_ascii_strncasecmp(src, "cid:", 4)) {
        GMimePart *p = msg_find_cid(h->root, src + 4);
        if (p)
            bytes = msg_part_bytes(p);
    } else if (!g_ascii_strncasecmp(src, "data:", 5)) {
        const char *comma = strchr(src, ',');
        if (comma && strstr(src, ";base64")) {
            gsize   n;
            guchar *d = g_base64_decode(comma + 1, &n);
            bytes = g_bytes_new_take(d, n);
        }
    }
    if (!bytes)
        return NULL;
    l = gdk_pixbuf_loader_new();
    if (gdk_pixbuf_loader_write(l, g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes), NULL) &&
        gdk_pixbuf_loader_close(l, NULL)) {
        GdkPixbuf *orig = gdk_pixbuf_loader_get_pixbuf(l);
        if (orig) {
            int w = gdk_pixbuf_get_width(orig), ht = gdk_pixbuf_get_height(orig);
            if (w > h->maxw)
                pix = gdk_pixbuf_scale_simple(orig, h->maxw, MAX(1, ht * h->maxw / w),
                                              GDK_INTERP_BILINEAR);
            else
                pix = g_object_ref(orig);
        }
    } else {
        gdk_pixbuf_loader_close(l, NULL);
    }
    g_object_unref(l);
    g_bytes_unref(bytes);
    return pix;
}

static void
image(Html *h, const char *t, gsize len)
{
    char      *src = attr(t, len, "src");
    char      *alt = attr(t, len, "alt");
    GdkPixbuf *pix = src ? load_image(h, src) : NULL;

    if (pix) {
        GtkTextIter end;
        if (h->space && h->nl == 0)
            put(h, " ", 1, FALSE);
        h->space = FALSE;
        gtk_text_buffer_get_end_iter(h->buf, &end);
        gtk_text_buffer_insert_pixbuf(h->buf, &end, pix);
        h->nl = 0;
        g_object_unref(pix);
    } else if (src && (!g_ascii_strncasecmp(src, "http:", 5) ||
                       !g_ascii_strncasecmp(src, "https:", 6) ||
                       !g_ascii_strncasecmp(src, "//", 2))) {
        int w = 0;
        char *ws = attr(t, len, "width");
        if (ws)
            w = atoi(ws);
        g_free(ws);
        /* las de 1 px son para saber si se abrió el correo: ni se cuentan */
        if (w != 1) {
            h->remote++;
            if (alt && *alt) {
                char *s = g_strdup_printf("[%s]", alt);
                GtkTextIter end;
                GtkTextMark *m;
                GtkTextIter  a;
                gtk_text_buffer_get_end_iter(h->buf, &end);
                m = gtk_text_buffer_create_mark(h->buf, NULL, &end, TRUE);
                put(h, s, -1, TRUE);
                gtk_text_buffer_get_iter_at_mark(h->buf, &a, m);
                gtk_text_buffer_get_end_iter(h->buf, &end);
                gtk_text_buffer_apply_tag(h->buf, tag(h->buf, "gris"), &a, &end);
                gtk_text_buffer_delete_mark(h->buf, m);
                g_free(s);
            }
        }
    }
    g_free(src);
    g_free(alt);
}

static void
open_tag(Html *h, const char *t, gsize len, gboolean closing)
{
    static const char *skips[] = { "style", "script", "head", "title", NULL };
    int i;

    for (i = 0; skips[i]; i++)
        if (is(t, len, skips[i])) {
            if (closing)
                h->skip = MAX(0, h->skip - 1);
            else if (t[len - 1] != '/')
                h->skip++;
            return;
        }
    if (h->skip)
        return;

    {   /* estilos que se anidan: un contador por estilo */
        static const struct { const char *n; gsize off; } st[] = {
            { "b", G_STRUCT_OFFSET(Html, bold) }, { "strong", G_STRUCT_OFFSET(Html, bold) },
            { "i", G_STRUCT_OFFSET(Html, ital) }, { "em", G_STRUCT_OFFSET(Html, ital) },
            { "cite", G_STRUCT_OFFSET(Html, ital) },
            { "u", G_STRUCT_OFFSET(Html, under) }, { "ins", G_STRUCT_OFFSET(Html, under) },
            { "s", G_STRUCT_OFFSET(Html, strike) }, { "strike", G_STRUCT_OFFSET(Html, strike) },
            { "del", G_STRUCT_OFFSET(Html, strike) },
            { "small", G_STRUCT_OFFSET(Html, small) }, { "sub", G_STRUCT_OFFSET(Html, small) },
            { "sup", G_STRUCT_OFFSET(Html, small) },
        };
        for (i = 0; i < (int) G_N_ELEMENTS(st); i++)
            if (is(t, len, st[i].n)) {
                int *f = G_STRUCT_MEMBER_P(h, st[i].off);
                *f = MAX(0, *f + (closing ? -1 : 1));
                return;
            }
    }
    if (len >= 2 && (t[0] == 'h' || t[0] == 'H') && t[1] >= '1' && t[1] <= '6' &&
        (len == 2 || g_ascii_isspace(t[2]))) {
        breaks(h, 2);
        h->head = closing ? 0 : MIN(t[1] - '0', 3);
        return;
    }
    if (is(t, len, "br")) {
        put(h, "\n", 1, FALSE);
        h->space = FALSE;
    } else if (is(t, len, "p")) {
        breaks(h, 2);
    } else if (is(t, len, "div") || is(t, len, "section") || is(t, len, "article") ||
               is(t, len, "header") || is(t, len, "footer") || is(t, len, "center") ||
               is(t, len, "table") || is(t, len, "dl") || is(t, len, "dt") ||
               is(t, len, "dd")) {
        breaks(h, 1);
    } else if (is(t, len, "pre")) {
        breaks(h, 1);
        h->pre += closing ? -1 : 1;
        h->pre = MAX(0, h->pre);
    } else if (is(t, len, "blockquote")) {
        breaks(h, 1);
        h->quote += closing ? -1 : 1;
        h->quote = MAX(0, h->quote);
    } else if (is(t, len, "ul") || is(t, len, "ol")) {
        breaks(h, 1);
        if (!closing) {
            int v = is(t, len, "ol") ? 1 : -1;
            g_array_append_val(h->lists, v);
        } else if (h->lists->len) {
            g_array_set_size(h->lists, h->lists->len - 1);
        }
    } else if (is(t, len, "li") && !closing) {
        breaks(h, 1);
        if (h->lists->len) {
            int *v = &g_array_index(h->lists, int, h->lists->len - 1);
            if (*v < 0) {
                put(h, "•  ", -1, TRUE);
            } else {
                char num[16];
                g_snprintf(num, sizeof num, "%d.  ", (*v)++);
                put(h, num, -1, TRUE);
            }
        } else {
            put(h, "•  ", -1, TRUE);
        }
    } else if (is(t, len, "tr")) {
        breaks(h, 1);
        h->cell = FALSE;
    } else if ((is(t, len, "td") || is(t, len, "th")) && !closing) {
        if (h->cell && h->nl == 0)
            put(h, "\t", 1, FALSE);   /* columnas alineadas con tabuladores */
        h->cell = TRUE;
        if (is(t, len, "th"))
            h->bold++;
    } else if (is(t, len, "th") && closing) {
        h->bold = MAX(0, h->bold - 1);
    } else if (is(t, len, "hr")) {
        breaks(h, 1);
        put(h, "──────────────────────────────", -1, FALSE);
        breaks(h, 1);
    } else if (is(t, len, "a")) {
        if (!closing) {
            char *href = attr(t, len, "href");
            g_ptr_array_add(h->links, href && *href && href[0] != '#'
                                      ? link_tag(h->buf, href) : NULL);
            g_free(href);
        } else if (h->links->len) {
            g_ptr_array_set_size(h->links, h->links->len - 1);
        }
    } else if (is(t, len, "img") && !closing) {
        image(h, t, len);
    }
}

guint
body_show_html(GtkWidget *tv, const char *html, GMimeObject *root)
{
    Html        h = { 0 };
    const char *p = html, *run = html;
    GtkAllocation al;

    h.buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
    h.tv = tv;
    h.root = root;
    gtk_widget_get_allocation(tv, &al);
    h.maxw = al.width > 100 ? al.width - 40 : 600;
    h.lists = g_array_new(FALSE, FALSE, sizeof(int));
    h.links = g_ptr_array_new();
    create_tags(h.buf);
    gtk_text_buffer_set_text(h.buf, "", 0);

    while (*p) {
        if (*p != '<') {
            p++;
            continue;
        }
        text_run(&h, run, p - run);
        if (!strncmp(p, "<!--", 4)) {   /* comentario */
            const char *e = strstr(p + 4, "-->");
            p = run = e ? e + 3 : p + strlen(p);
            continue;
        }
        {
            const char *e = strchr(p, '>');
            const char *t = p + 1;
            gboolean    closing = FALSE;
            if (!e)
                break;
            if (*t == '/') {
                closing = TRUE;
                t++;
            }
            if (g_ascii_isalpha(*t))
                open_tag(&h, t, e - t, closing);
            p = run = e + 1;
        }
    }
    text_run(&h, run, p - run);

    {   /* sin renglones vacíos al final */
        GtkTextIter a, b;
        gtk_text_buffer_get_end_iter(h.buf, &b);
        a = b;
        while (gtk_text_iter_backward_char(&a) && gtk_text_iter_get_char(&a) == '\n')
            ;
        if (!gtk_text_iter_is_end(&a))
            gtk_text_iter_forward_char(&a);
        gtk_text_buffer_delete(h.buf, &a, &b);
    }
    g_array_free(h.lists, TRUE);
    g_ptr_array_free(h.links, TRUE);
    return h.remote;
}

/* ---------- en el navegador ---------- */

static const char *
ext_of(GMimePart *p)
{
    GMimeContentType *ct = g_mime_object_get_content_type(GMIME_OBJECT(p));
    const char       *sub = ct ? g_mime_content_type_get_media_subtype(ct) : NULL;
    if (!sub)
        return "bin";
    if (!g_ascii_strcasecmp(sub, "jpeg"))
        return "jpg";
    if (!g_ascii_strcasecmp(sub, "svg+xml"))
        return "svg";
    return sub;
}

gboolean
body_open_in_browser(const char *html, GMimeObject *root, GError **err)
{
    char       *dir = g_build_filename(g_get_user_cache_dir(), "pelicanmail", "html", NULL);
    GDir       *d;
    const char *e;
    GString    *out = g_string_new(NULL);
    const char *p = html;
    char       *index, *uri;
    int         n = 0;
    gboolean    ok;

    /* lo del mensaje anterior se borra */
    g_mkdir_with_parents(dir, 0700);
    if ((d = g_dir_open(dir, 0, NULL))) {
        while ((e = g_dir_read_name(d))) {
            char *f = g_build_filename(dir, e, NULL);
            g_unlink(f);
            g_free(f);
        }
        g_dir_close(d);
    }
    /* «cid:…» -> archivos al lado */
    while (*p) {
        const char *c = strstr(p, "cid:");
        if (!c) {
            g_string_append(out, p);
            break;
        }
        g_string_append_len(out, p, c - p);
        {
            const char *end = c + 4;
            char       *id;
            GMimePart  *part;
            while (*end && *end != '"' && *end != '\'' && *end != ')' && *end != '>' &&
                   !g_ascii_isspace(*end))
                end++;
            id = g_strndup(c + 4, end - (c + 4));
            part = msg_find_cid(root, id);
            if (part) {
                GBytes *b = msg_part_bytes(part);
                char   *name = g_strdup_printf("imagen-%d.%s", ++n, ext_of(part));
                char   *f = g_build_filename(dir, name, NULL);
                if (b)
                    g_file_set_contents(f, g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL);
                g_string_append(out, name);
                if (b)
                    g_bytes_unref(b);
                g_free(f);
                g_free(name);
            } else {
                g_string_append_len(out, c, end - c);
            }
            g_free(id);
            p = end;
        }
    }
    index = g_build_filename(dir, "mensaje.html", NULL);
    ok = g_file_set_contents(index, out->str, out->len, err);
    g_chmod(index, 0600);
    if (ok) {
        uri = g_filename_to_uri(index, NULL, NULL);
        ok = gtk_show_uri(NULL, uri, GDK_CURRENT_TIME, err);
        g_free(uri);
    }
    g_free(index);
    g_free(dir);
    g_string_free(out, TRUE);
    return ok;
}
