/* smtp.c - cliente SMTP mínimo sobre GIO
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include "smtp.h"
#include "imap.h"
#include "i18n.h"
#include "netlog.h"

#define IO_TIMEOUT 60   /* segundos */

GQuark
smtp_error_quark(void)
{
    return g_quark_from_static_string("pelicanmail-smtp");
}

typedef struct {
    GSocketConnection *sock;
    GIOStream         *io;
    GDataInputStream  *in;
    GOutputStream     *out;
    GCancellable      *cancel;
    char              *ehlo;      /* respuesta al EHLO (extensiones) */
    gboolean           hide;      /* autenticando: no registrar lo enviado */
} Smtp;

static void
set_streams(Smtp *s, GIOStream *io)
{
    if (s->in)
        g_object_unref(s->in);
    s->io = io;
    s->in = g_data_input_stream_new(g_io_stream_get_input_stream(io));
    g_filter_input_stream_set_close_base_stream(G_FILTER_INPUT_STREAM(s->in), FALSE);
    g_data_input_stream_set_newline_type(s->in, G_DATA_STREAM_NEWLINE_TYPE_LF);
    s->out = g_io_stream_get_output_stream(io);
}

static void
smtp_free(Smtp *s)
{
    if (!s)
        return;
    if (s->in)
        g_object_unref(s->in);
    if (s->io && s->io != G_IO_STREAM(s->sock)) {
        g_io_stream_close(s->io, NULL, NULL);
        g_object_unref(s->io);
    }
    if (s->sock) {
        g_io_stream_close(G_IO_STREAM(s->sock), NULL, NULL);
        g_object_unref(s->sock);
    }
    g_free(s->ehlo);
    g_free(s);
}

static Smtp *
open_socket(const char *host, int port, GCancellable *cancel, GError **err)
{
    Smtp          *s = g_new0(Smtp, 1);
    GSocketClient *client = g_socket_client_new();

    s->cancel = cancel;
    g_socket_client_set_timeout(client, IO_TIMEOUT);
    netlog(NETLOG_INFO, "SMTP", _("Connecting to %s, port %d…"), host, port);
    s->sock = g_socket_client_connect_to_host(client, host, port, cancel, err);
    g_object_unref(client);
    if (!s->sock) {
        netlog(NETLOG_ERROR, "SMTP", _("Could not connect: %s"),
               err && *err ? (*err)->message : "?");
        smtp_free(s);
        return NULL;
    }
    set_streams(s, G_IO_STREAM(s->sock));
    return s;
}

static void
set_timeout(Smtp *s, guint seconds)
{
    g_socket_set_timeout(g_socket_connection_get_socket(s->sock), seconds);
}

/* Lee una respuesta (varias líneas «250-…» y la última «250 …»).
 * Devuelve el código o 0 si se cortó; *text: todo el texto */
static int
reply(Smtp *s, char **text, GError **err)
{
    GString *all = g_string_new(NULL);
    int      code = 0;

    for (;;) {
        gsize len = 0;
        char *line = g_data_input_stream_read_line(s->in, &len, s->cancel, err);
        if (!line) {
            if (err && !*err)
                g_set_error(err, SMTP_ERROR, SMTP_ERROR_PROTOCOL,
                            _("The server closed the connection"));
            g_string_free(all, TRUE);
            return 0;
        }
        if (len && line[len - 1] == '\r')
            line[--len] = '\0';
        netlog_data(NETLOG_RECV, "SMTP", line, len);
        if (len < 3 || !g_ascii_isdigit(line[0])) {
            g_set_error(err, SMTP_ERROR, SMTP_ERROR_PROTOCOL,
                        _("Unexpected response from the server: %s"), line);
            g_free(line);
            g_string_free(all, TRUE);
            return 0;
        }
        code = atoi(line);
        if (all->len)
            g_string_append_c(all, '\n');
        g_string_append(all, len > 4 ? line + 4 : "");
        if (len < 4 || line[3] != '-') {
            g_free(line);
            break;
        }
        g_free(line);
    }
    if (text)
        *text = g_string_free(all, FALSE);
    else
        g_string_free(all, TRUE);
    return code;
}

static gboolean
send_line(Smtp *s, GError **err, const char *fmt, ...)
{
    va_list  ap;
    char    *l, *full;
    gboolean ok;

    va_start(ap, fmt);
    l = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    full = g_strconcat(l, "\r\n", NULL);
    if (!s->hide)
        netlog_data(NETLOG_SEND, "SMTP", l, strlen(l));
    else if (g_str_has_prefix(l, "AUTH "))
        netlog(NETLOG_SEND, "SMTP", "AUTH %s%s", l[5] == 'P' ? "PLAIN" : "LOGIN",
               l[5] == 'P' ? " ********" : "");
    else
        netlog(NETLOG_SEND, "SMTP", "********");
    ok = g_output_stream_write_all(s->out, full, strlen(full), NULL, s->cancel, err) &&
         g_output_stream_flush(s->out, s->cancel, err);
    memset(full, 0, strlen(full));   /* puede llevar la contraseña */
    memset(l, 0, strlen(l));
    g_free(full);
    g_free(l);
    return ok;
}

/* Comando y respuesta; FALSE si el código no es el esperado (primer dígito) */
static gboolean
cmd(Smtp *s, char expect, int errcode, char **text, GError **err, const char *fmt, ...)
{
    va_list  ap;
    char    *l, *t = NULL;
    int      code;
    gboolean ok;

    va_start(ap, fmt);
    l = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    ok = send_line(s, err, "%s", l);
    memset(l, 0, strlen(l));
    g_free(l);
    if (!ok)
        return FALSE;
    code = reply(s, &t, err);
    if (!code) {
        g_free(t);
        return FALSE;
    }
    if (code / 100 != expect - '0') {
        g_set_error(err, SMTP_ERROR, errcode, "%d %s", code, t ? t : "");
        g_free(t);
        return FALSE;
    }
    if (text)
        *text = t;
    else
        g_free(t);
    return TRUE;
}

static gboolean
has_ext(Smtp *s, const char *ext)
{
    char **lines = g_strsplit(s->ehlo ? s->ehlo : "", "\n", -1);
    gboolean r = FALSE;
    int      i;
    for (i = 0; lines[i] && !r; i++) {
        size_t n = strlen(ext);
        r = !g_ascii_strncasecmp(lines[i], ext, n) && (!lines[i][n] || lines[i][n] == ' ' ||
                                                        lines[i][n] == '=');
    }
    g_strfreev(lines);
    return r;
}

/* «AUTH PLAIN LOGIN»: ¿ofrece ese mecanismo? */
static gboolean
has_auth(Smtp *s, const char *mech)
{
    char **lines = g_strsplit(s->ehlo ? s->ehlo : "", "\n", -1);
    gboolean r = FALSE;
    int      i;
    for (i = 0; lines[i] && !r; i++) {
        if (!g_ascii_strncasecmp(lines[i], "AUTH", 4) && (lines[i][4] == ' ' ||
                                                           lines[i][4] == '=')) {
            char **w = g_strsplit_set(lines[i] + 5, " ", -1);
            int    j;
            for (j = 0; w[j] && !r; j++)
                r = !g_ascii_strcasecmp(w[j], mech);
            g_strfreev(w);
        }
    }
    g_strfreev(lines);
    return r;
}

static gboolean
ehlo(Smtp *s, GError **err)
{
    const char *name = g_get_host_name();
    g_free(s->ehlo);
    s->ehlo = NULL;
    /* el nombre de la máquina sin dominio a veces se rechaza: usar [127.0.0.1]
     * es lo más compatible si no tiene puntos */
    if (!strchr(name, '.'))
        name = "[127.0.0.1]";
    return cmd(s, '2', SMTP_ERROR_PROTOCOL, &s->ehlo, err, "EHLO %s", name);
}

static gboolean
greeting(Smtp *s, guint timeout, GError **err)
{
    char *t = NULL;
    int   code;
    if (timeout)
        set_timeout(s, timeout);
    code = reply(s, &t, err);
    set_timeout(s, IO_TIMEOUT);
    if (code && code != 220) {
        g_set_error(err, SMTP_ERROR, SMTP_ERROR_PROTOCOL,
                    _("The server rejected the connection: %d %s"), code, t ? t : "");
        code = 0;
    }
    g_free(t);
    return code == 220;
}

static gboolean
do_starttls(Smtp *s, const SmtpServer *srv, char **cert_fpr, char **cert_info, GError **err)
{
    GIOStream *tls;
    if (!has_ext(s, "STARTTLS")) {
        g_set_error(err, SMTP_ERROR, SMTP_ERROR_NO_TLS,
                    _("The server does not offer encryption on port %d (neither direct TLS "
                      "nor STARTTLS); try SSL/TLS on port 465"), srv->port);
        return FALSE;
    }
    if (!cmd(s, '2', SMTP_ERROR_PROTOCOL, NULL, err, "STARTTLS"))
        return FALSE;
    tls = tls_wrap(G_IO_STREAM(s->sock), srv->host, srv->port, srv->trusted_fpr, s->cancel,
                   cert_fpr, cert_info, err);
    if (!tls)
        return FALSE;
    set_streams(s, tls);
    return ehlo(s, err);   /* las extensiones cambian después de TLS */
}

/* Conecta y deja la sesión lista (EHLO hecho, cifrada si corresponde) */
static Smtp *
smtp_connect(const SmtpServer *srv, GCancellable *cancel, char **cert_fpr, char **cert_info,
             AccountSecurity *used_sec, GError **err)
{
    AccountSecurity sec = srv->sec;
    Smtp           *s = open_socket(srv->host, srv->port, cancel, err);

    if (!s)
        return NULL;
    if (sec == SEC_SSL) {
        GError    *e = NULL;
        GIOStream *tls = tls_wrap(G_IO_STREAM(s->sock), srv->host, srv->port,
                                  srv->trusted_fpr, cancel, cert_fpr, cert_info, &e);
        if (tls) {
            set_streams(s, tls);
        } else if (g_error_matches(e, IMAP_ERROR, IMAP_ERROR_CERT)) {
            g_propagate_error(err, e);
            smtp_free(s);
            return NULL;
        } else {
            /* ¿el puerto habla SMTP sin cifrar (587 con SSL/TLS elegido)?
             * Entonces STARTTLS; nunca se sigue sin cifrar. */
            smtp_free(s);
            s = open_socket(srv->host, srv->port, cancel, NULL);
            if (!s || !greeting(s, 10, NULL)) {
                g_set_error(err, SMTP_ERROR, SMTP_ERROR_PROTOCOL,
                            _("TLS error on port %d: %s. Check that port and security "
                              "match (465 = SSL/TLS, 587 = STARTTLS)."),
                            srv->port, e->message);
                g_error_free(e);
                smtp_free(s);
                return NULL;
            }
            g_error_free(e);
            sec = SEC_STARTTLS;
            if (!ehlo(s, err) || !do_starttls(s, srv, cert_fpr, cert_info, err)) {
                smtp_free(s);
                return NULL;
            }
            if (used_sec)
                *used_sec = sec;
            return s;
        }
        if (!greeting(s, 0, err) || !ehlo(s, err)) {
            smtp_free(s);
            return NULL;
        }
    } else {
        GError *e = NULL;
        if (!greeting(s, sec == SEC_STARTTLS ? 10 : 0, &e)) {
            smtp_free(s);
            if (sec == SEC_STARTTLS && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
                /* el puerto espera TLS directo (465): probar así */
                SmtpServer alt = *srv;
                g_error_free(e);
                alt.sec = SEC_SSL;
                return smtp_connect(&alt, cancel, cert_fpr, cert_info, used_sec, err);
            }
            g_propagate_error(err, e);
            return NULL;
        }
        if (!ehlo(s, err) ||
            (sec == SEC_STARTTLS && !do_starttls(s, srv, cert_fpr, cert_info, err))) {
            smtp_free(s);
            return NULL;
        }
    }
    if (used_sec)
        *used_sec = sec;
    return s;
}

static gboolean
authenticate(Smtp *s, const SmtpServer *srv, GError **err)
{
    GError  *e = NULL;
    gboolean ok;

    if (!srv->user || !*srv->user)
        return TRUE;
    s->hide = TRUE;
    if (has_auth(s, "PLAIN") || !has_auth(s, "LOGIN")) {
        gsize  ul = strlen(srv->user), pl = strlen(srv->pass ? srv->pass : "");
        guchar *raw = g_malloc(ul + pl + 2);
        char   *b64;
        raw[0] = 0;
        memcpy(raw + 1, srv->user, ul);
        raw[ul + 1] = 0;
        memcpy(raw + ul + 2, srv->pass ? srv->pass : "", pl);
        b64 = g_base64_encode(raw, ul + pl + 2);
        memset(raw, 0, ul + pl + 2);
        g_free(raw);
        ok = cmd(s, '2', SMTP_ERROR_AUTH, NULL, &e, "AUTH PLAIN %s", b64);
        memset(b64, 0, strlen(b64));
        g_free(b64);
    } else {
        char *u = g_base64_encode((const guchar *) srv->user, strlen(srv->user));
        char *p = g_base64_encode((const guchar *) (srv->pass ? srv->pass : ""),
                                  strlen(srv->pass ? srv->pass : ""));
        ok = cmd(s, '3', SMTP_ERROR_AUTH, NULL, &e, "AUTH LOGIN") &&
             cmd(s, '3', SMTP_ERROR_AUTH, NULL, &e, "%s", u) &&
             cmd(s, '2', SMTP_ERROR_AUTH, NULL, &e, "%s", p);
        memset(p, 0, strlen(p));
        g_free(u);
        g_free(p);
    }
    s->hide = FALSE;
    if (!ok) {
        if (e && e->domain == SMTP_ERROR && e->code == SMTP_ERROR_AUTH)
            g_set_error(err, SMTP_ERROR, SMTP_ERROR_AUTH,
                        _("The server rejected the user or password: %s"), e->message);
        else
            g_propagate_error(err, g_error_copy(e));
        g_clear_error(&e);
    }
    return ok;
}

/* DATA: líneas con CRLF y un punto extra al comienzo de las que empiezan
 * con punto (RFC 5321 §4.5.2) */
static gboolean
send_data(Smtp *s, GBytes *msg, GError **err)
{
    gsize       len;
    const char *p = g_bytes_get_data(msg, &len), *end = p + len;
    GString    *out = g_string_sized_new(len + len / 50 + 16);

    while (p < end) {
        const char *nl = memchr(p, '\n', end - p);
        const char *le = nl ? nl : end;
        gsize       n = le - p;
        if (n && p[n - 1] == '\r')
            n--;
        if (n && p[0] == '.')
            g_string_append_c(out, '.');
        g_string_append_len(out, p, n);
        g_string_append(out, "\r\n");
        p = nl ? nl + 1 : end;
    }
    g_string_append(out, ".\r\n");
    netlog(NETLOG_SEND, "SMTP", _("[message: %lu bytes]"), (gulong) len);
    {
        gboolean ok = g_output_stream_write_all(s->out, out->str, out->len, NULL, s->cancel,
                                                err) &&
                      g_output_stream_flush(s->out, s->cancel, err);
        g_string_free(out, TRUE);
        if (!ok)
            return FALSE;
    }
    {
        char *t = NULL;
        int   code = reply(s, &t, err);
        if (code && code / 100 != 2)
            g_set_error(err, SMTP_ERROR, SMTP_ERROR_REJECTED,
                        _("The server did not accept the message: %d %s"), code, t ? t : "");
        g_free(t);
        return code / 100 == 2;
    }
}

gboolean
smtp_send(const SmtpServer *srv, const char *from, GPtrArray *rcpts, GBytes *msg,
          GCancellable *cancel, char **cert_fpr, char **cert_info, AccountSecurity *used_sec,
          GError **err)
{
    Smtp    *s = smtp_connect(srv, cancel, cert_fpr, cert_info, used_sec, err);
    gboolean ok = FALSE;
    guint    i;

    if (!s)
        return FALSE;
    if (!authenticate(s, srv, err))
        goto out;
    if (!cmd(s, '2', SMTP_ERROR_REJECTED, NULL, err, "MAIL FROM:<%s>", from))
        goto out;
    for (i = 0; i < rcpts->len; i++) {
        GError *e = NULL;
        if (!cmd(s, '2', SMTP_ERROR_REJECTED, NULL, &e, "RCPT TO:<%s>",
                 (char *) rcpts->pdata[i])) {
            g_set_error(err, SMTP_ERROR, SMTP_ERROR_REJECTED,
                        _("The server rejected the recipient %s: %s"),
                        (char *) rcpts->pdata[i], e->message);
            g_error_free(e);
            goto out;
        }
    }
    if (!cmd(s, '3', SMTP_ERROR_REJECTED, NULL, err, "DATA") || !send_data(s, msg, err))
        goto out;
    ok = TRUE;
    send_line(s, NULL, "QUIT");
    reply(s, NULL, NULL);
out:
    smtp_free(s);
    return ok;
}
