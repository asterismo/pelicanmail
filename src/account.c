/* account.c - cuentas de correo: modelo, almacenamiento y autodetección
 *
 * La configuración va en ~/.config/pelicanmail/accounts.conf y las
 * contraseñas en ~/.config/pelicanmail/passwords, un archivo aparte con
 * permisos 0600 (solo legible por el usuario). Así la configuración se
 * puede copiar o respaldar sin llevarse las contraseñas.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include "account.h"
#include "i18n.h"

static GPtrArray *accounts = NULL;

/* ---------- modelo ---------- */

Account *
account_new(void)
{
    Account *a = g_new0(Account, 1);
    a->in_proto = PROTO_IMAP;
    a->in_security = SEC_SSL;
    a->in_port = 993;
    a->smtp_security = SEC_STARTTLS;
    a->smtp_port = 587;
    a->smtp_auth = TRUE;
    a->signature = g_strdup(_("Sent with PelicanMail"));   /* firma por defecto */
    a->smtp_same_login = TRUE;
    a->remember_password = TRUE;
    a->enabled = TRUE;
    return a;
}

Account *
account_copy(const Account *a)
{
    Account *c = g_new0(Account, 1);
    *c = *a;
    c->id = g_strdup(a->id);
    c->name = g_strdup(a->name);
    c->fullname = g_strdup(a->fullname);
    c->email = g_strdup(a->email);
    c->in_server = g_strdup(a->in_server);
    c->in_user = g_strdup(a->in_user);
    c->smtp_server = g_strdup(a->smtp_server);
    c->smtp_user = g_strdup(a->smtp_user);
    c->in_password = g_strdup(a->in_password);
    c->smtp_password = g_strdup(a->smtp_password);
    c->signature = g_strdup(a->signature);
    c->tls_fpr = g_strdup(a->tls_fpr);
    c->smtp_tls_fpr = g_strdup(a->smtp_tls_fpr);
    return c;
}

static void
secure_free(char *s)
{
    if (s) {
        memset(s, 0, strlen(s));   /* no dejar contraseñas en memoria liberada */
        g_free(s);
    }
}

void
account_free(Account *a)
{
    if (!a)
        return;
    g_free(a->id); g_free(a->name); g_free(a->fullname); g_free(a->email);
    g_free(a->in_server); g_free(a->in_user);
    g_free(a->smtp_server); g_free(a->smtp_user);
    secure_free(a->in_password);
    secure_free(a->smtp_password);
    g_free(a->signature);
    g_free(a->tls_fpr);
    g_free(a->smtp_tls_fpr);
    g_free(a);
}

const char *
account_proto_name(AccountProto p)
{
    return p == PROTO_POP3 ? "POP3" : "IMAP";
}

int
account_default_port(gboolean smtp, AccountProto proto, AccountSecurity sec)
{
    if (smtp)
        return sec == SEC_SSL ? 465 : 587;
    if (proto == PROTO_POP3)
        return sec == SEC_SSL ? 995 : 110;
    return sec == SEC_SSL ? 993 : 143;
}

/* ---------- autodetección por dominio ---------- */

typedef struct {
    const char     *domains;      /* separados por espacio */
    const char     *provider;
    const char     *imap; int imap_port;
    const char     *smtp; int smtp_port; AccountSecurity smtp_sec;
    gboolean        user_is_local;  /* usuario = parte antes de la @ */
    const char     *note;
} Provider;

static const Provider providers[] = {
    { "gmail.com googlemail.com", "Gmail",
      "imap.gmail.com", 993, "smtp.gmail.com", 587, SEC_STARTTLS, FALSE,
      N_("Gmail requires an “app password” (Google Account → Security → "
         "2-Step Verification → App passwords). Your normal password will "
         "not work.") },
    { "outlook.com hotmail.com live.com msn.com", "Outlook.com",
      "outlook.office365.com", 993, "smtp-mail.outlook.com", 587, SEC_STARTTLS, FALSE,
      N_("Microsoft no longer accepts user name and password on "
         "Outlook.com/Hotmail: it requires OAuth2, which PelicanMail does "
         "not support yet.") },
    { "yahoo.com yahoo.com.ar yahoo.es ymail.com", "Yahoo",
      "imap.mail.yahoo.com", 993, "smtp.mail.yahoo.com", 465, SEC_SSL, FALSE,
      N_("Yahoo requires an “app password” generated in the account's security settings.") },
    { "icloud.com me.com mac.com", "iCloud",
      "imap.mail.me.com", 993, "smtp.mail.me.com", 587, SEC_STARTTLS, TRUE,
      N_("iCloud requires an “app-specific password” (appleid.apple.com).") },
    { "gmx.com gmx.net gmx.de gmx.es", "GMX",
      "imap.gmx.net", 993, "mail.gmx.net", 587, SEC_STARTTLS, FALSE, NULL },
    { "posteo.de posteo.net", "Posteo",
      "posteo.de", 993, "posteo.de", 587, SEC_STARTTLS, FALSE, NULL },
    { "riseup.net", "Riseup",
      "mail.riseup.net", 993, "mail.riseup.net", 465, SEC_SSL, TRUE, NULL },
    { "disroot.org", "Disroot",
      "disroot.org", 993, "disroot.org", 587, SEC_STARTTLS, TRUE, NULL },
    { "proton.me protonmail.com pm.me", "Proton Mail (Bridge)",
      "127.0.0.1", 1143, "127.0.0.1", 1025, SEC_STARTTLS, FALSE,
      N_("Proton Mail only works through Proton Mail Bridge running on "
         "this computer; use the password the Bridge shows.") },
};

static const Provider *
find_provider(const char *email)
{
    const char *at = email ? strrchr(email, '@') : NULL;
    guint       i;

    if (!at || !at[1])
        return NULL;
    for (i = 0; i < G_N_ELEMENTS(providers); i++) {
        char **doms = g_strsplit(providers[i].domains, " ", -1);
        gboolean hit = g_strv_contains((const char * const *) doms, at + 1);
        g_strfreev(doms);
        if (hit)
            return &providers[i];
    }
    return NULL;
}

const char *
account_provider_note(const char *email)
{
    const Provider *p = find_provider(email);
    return p && p->note ? _(p->note) : NULL;
}

const char *
account_guess_servers(Account *a)
{
    const Provider *p = find_provider(a->email);
    const char     *at = a->email ? strrchr(a->email, '@') : NULL;

    if (!at || !at[1])
        return NULL;

    g_free(a->in_server); g_free(a->smtp_server); g_free(a->in_user);
    a->in_proto = PROTO_IMAP;
    if (p) {
        a->in_server = g_strdup(p->imap);
        a->in_port = p->imap_port;
        a->in_security = p->imap_port == 1143 ? SEC_STARTTLS : SEC_SSL;
        a->smtp_server = g_strdup(p->smtp);
        a->smtp_port = p->smtp_port;
        a->smtp_security = p->smtp_sec;
        a->in_user = p->user_is_local ? g_strndup(a->email, at - a->email)
                                      : g_strdup(a->email);
    } else {
        /* convención más común: imap.dominio / smtp.dominio */
        a->in_server = g_strconcat("imap.", at + 1, NULL);
        a->in_port = 993;
        a->in_security = SEC_SSL;
        a->smtp_server = g_strconcat("smtp.", at + 1, NULL);
        a->smtp_port = 587;
        a->smtp_security = SEC_STARTTLS;
        a->in_user = g_strdup(a->email);
    }
    a->smtp_auth = TRUE;
    a->smtp_same_login = TRUE;
    return p ? p->provider : NULL;
}

/* ---------- lista global ---------- */

GPtrArray *
accounts_get(void)
{
    if (!accounts)
        accounts = g_ptr_array_new_with_free_func((GDestroyNotify) account_free);
    return accounts;
}

char *
accounts_new_id(void)
{
    GPtrArray *arr = accounts_get();
    int        n = 1;
    guint      i;

    for (;;) {
        char    *id = g_strdup_printf("cuenta-%d", n++);
        gboolean used = FALSE;
        for (i = 0; i < arr->len && !used; i++)
            used = g_strcmp0(((Account *) arr->pdata[i])->id, id) == 0;
        if (!used)
            return id;
        g_free(id);
    }
}

void
accounts_add(Account *a)
{
    GPtrArray *arr = accounts_get();
    if (!a->id)
        a->id = accounts_new_id();
    if (arr->len == 0)
        a->is_default = TRUE;
    g_ptr_array_add(arr, a);
}

void
accounts_remove(Account *a)
{
    GPtrArray *arr = accounts_get();
    gboolean   was_default = a->is_default;

    g_ptr_array_remove(arr, a);   /* libera la cuenta */
    if (was_default && arr->len > 0)
        ((Account *) arr->pdata[0])->is_default = TRUE;
}

void
accounts_set_default(Account *a)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; i < arr->len; i++)
        ((Account *) arr->pdata[i])->is_default = (arr->pdata[i] == a);
}

Account *
accounts_default(void)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; i < arr->len; i++)
        if (((Account *) arr->pdata[i])->is_default)
            return arr->pdata[i];
    return arr->len ? arr->pdata[0] : NULL;
}

/* Sube (delta -1) o baja (+1) una cuenta en la lista: es el orden del
 * árbol de carpetas y se guarda en accounts.conf */
gboolean
accounts_move(Account *a, int delta)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; i < arr->len; i++)
        if (arr->pdata[i] == a) {
            gint j = (gint) i + delta;
            if (j < 0 || (guint) j >= arr->len)
                return FALSE;
            arr->pdata[i] = arr->pdata[j];
            arr->pdata[j] = a;
            return TRUE;
        }
    return FALSE;
}

gboolean
accounts_any_enabled(void)
{
    GPtrArray *arr = accounts_get();
    guint      i;
    for (i = 0; i < arr->len; i++)
        if (((Account *) arr->pdata[i])->enabled)
            return TRUE;
    return FALSE;
}

/* ---------- archivos ---------- */

static char *
config_dir(void)
{
    return g_build_filename(g_get_user_config_dir(), "pelicanmail", NULL);
}

char *
accounts_config_path(void)
{
    char *d = config_dir();
    char *p = g_build_filename(d, "accounts.conf", NULL);
    g_free(d);
    return p;
}

char *
accounts_passwords_path(void)
{
    char *d = config_dir();
    char *p = g_build_filename(d, "passwords", NULL);
    g_free(d);
    return p;
}

static char *
kf_str(GKeyFile *kf, const char *g, const char *k)
{
    char *v = g_key_file_get_string(kf, g, k, NULL);
    return v ? v : g_strdup("");
}

static int
kf_int(GKeyFile *kf, const char *g, const char *k, int def)
{
    GError *e = NULL;
    int     v = g_key_file_get_integer(kf, g, k, &e);
    if (e) { g_error_free(e); return def; }
    return v;
}

static gboolean
kf_bool(GKeyFile *kf, const char *g, const char *k, gboolean def)
{
    GError  *e = NULL;
    gboolean v = g_key_file_get_boolean(kf, g, k, &e);
    if (e) { g_error_free(e); return def; }
    return v;
}

static AccountSecurity
sec_from(const char *s)
{
    if (g_strcmp0(s, "starttls") == 0) return SEC_STARTTLS;
    if (g_strcmp0(s, "ninguna") == 0) return SEC_NONE;
    return SEC_SSL;
}

static const char *
sec_to(AccountSecurity s)
{
    return s == SEC_STARTTLS ? "starttls" : s == SEC_NONE ? "ninguna" : "ssl";
}

void
accounts_load(void)
{
    GPtrArray *arr = accounts_get();
    GKeyFile  *kf = g_key_file_new(), *pw = g_key_file_new();
    char      *path = accounts_config_path(), *ppath = accounts_passwords_path();
    char     **groups;
    char      *def;
    int        i;

    g_ptr_array_set_size(arr, 0);
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL))
        goto out;
    g_key_file_load_from_file(pw, ppath, G_KEY_FILE_NONE, NULL);
    def = g_key_file_get_string(kf, "general", "predeterminada", NULL);

    groups = g_key_file_get_groups(kf, NULL);
    for (i = 0; groups[i]; i++) {
        const char *g = groups[i];
        Account    *a;
        char       *s;

        if (!g_str_has_prefix(g, "cuenta-"))
            continue;
        a = g_new0(Account, 1);
        a->id = g_strdup(g);
        a->name = kf_str(kf, g, "nombre");
        a->fullname = kf_str(kf, g, "remitente");
        a->email = kf_str(kf, g, "correo");
        s = kf_str(kf, g, "protocolo");
        a->in_proto = g_ascii_strcasecmp(s, "pop3") == 0 ? PROTO_POP3 : PROTO_IMAP;
        g_free(s);
        a->in_server = kf_str(kf, g, "entrada_servidor");
        s = kf_str(kf, g, "entrada_seguridad");
        a->in_security = sec_from(s); g_free(s);
        a->in_port = kf_int(kf, g, "entrada_puerto",
                            account_default_port(FALSE, a->in_proto, a->in_security));
        a->in_user = kf_str(kf, g, "entrada_usuario");
        a->smtp_server = kf_str(kf, g, "smtp_servidor");
        s = kf_str(kf, g, "smtp_seguridad");
        a->smtp_security = sec_from(s); g_free(s);
        a->smtp_port = kf_int(kf, g, "smtp_puerto",
                              account_default_port(TRUE, 0, a->smtp_security));
        a->smtp_auth = kf_bool(kf, g, "smtp_autenticacion", TRUE);
        a->enabled = kf_bool(kf, g, "habilitada", TRUE);
        a->smtp_same_login = kf_bool(kf, g, "smtp_mismo_usuario", TRUE);
        a->smtp_user = kf_str(kf, g, "smtp_usuario");
        a->remember_password = kf_bool(kf, g, "recordar_contrasena", TRUE);
        /* sin la clave «firma»: la de por defecto; con «firma=» vacía: ninguna */
        if (g_key_file_has_key(kf, g, "firma", NULL))
            a->signature = kf_str(kf, g, "firma");
        else
            a->signature = g_strdup(_("Sent with PelicanMail"));
        a->tls_fpr = g_key_file_get_string(kf, g, "certificado_aceptado", NULL);
        a->smtp_tls_fpr = g_key_file_get_string(kf, g, "certificado_smtp_aceptado", NULL);
        a->is_default = g_strcmp0(def, g) == 0;
        if (a->remember_password) {
            a->in_password = g_key_file_get_string(pw, g, "entrada", NULL);
            a->smtp_password = g_key_file_get_string(pw, g, "smtp", NULL);
        }
        g_ptr_array_add(arr, a);
    }
    g_strfreev(groups);
    g_free(def);
    if (arr->len && !accounts_default())
        ((Account *) arr->pdata[0])->is_default = TRUE;
out:
    g_key_file_free(kf);
    g_key_file_free(pw);
    g_free(path);
    g_free(ppath);
}

/* Escritura atómica con permisos dados (g_file_set_contents usa 0666&~umask) */
static gboolean
write_private(const char *path, const char *data, int mode, GError **err)
{
    char *tmp = g_strconcat(path, ".nuevo", NULL);
    int   fd;
    gsize len = strlen(data);
    gboolean ok = FALSE;

    fd = g_open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) {
        g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno),
                    _("Could not write %s: %s"), tmp, g_strerror(errno));
        goto out;
    }
    g_chmod(tmp, mode);   /* por si ya existía con otros permisos */
    if (write(fd, data, len) != (gssize) len || fsync(fd) != 0) {
        g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno),
                    _("Error writing %s: %s"), tmp, g_strerror(errno));
        close(fd);
        g_unlink(tmp);
        goto out;
    }
    close(fd);
    if (g_rename(tmp, path) != 0) {
        g_set_error(err, G_FILE_ERROR, g_file_error_from_errno(errno),
                    _("Could not replace %s: %s"), path, g_strerror(errno));
        g_unlink(tmp);
        goto out;
    }
    ok = TRUE;
out:
    g_free(tmp);
    return ok;
}

gboolean
accounts_save(GError **err)
{
    GPtrArray *arr = accounts_get();
    GKeyFile  *kf = g_key_file_new(), *pw = g_key_file_new();
    char      *dir = config_dir();
    char      *path = accounts_config_path(), *ppath = accounts_passwords_path();
    char      *data;
    Account   *def = accounts_default();
    gboolean   ok = FALSE;
    guint      i;

    g_mkdir_with_parents(dir, 0700);

    g_key_file_set_comment(kf, NULL, NULL,
        _(" PelicanMail accounts. The passwords are NOT here:\n they are "
          "kept separately in the “passwords” file (permissions 0600)."), NULL);
    if (def)
        g_key_file_set_string(kf, "general", "predeterminada", def->id);

    g_key_file_set_comment(pw, NULL, NULL,
        _(" PelicanMail passwords, in plain text: only your user\n should "
          "be able to read this file (permissions 0600). Do not share it."), NULL);

    for (i = 0; i < arr->len; i++) {
        Account    *a = arr->pdata[i];
        const char *g = a->id;

        g_key_file_set_string(kf, g, "nombre", a->name ? a->name : "");
        g_key_file_set_string(kf, g, "remitente", a->fullname ? a->fullname : "");
        g_key_file_set_string(kf, g, "correo", a->email ? a->email : "");
        g_key_file_set_string(kf, g, "protocolo", a->in_proto == PROTO_POP3 ? "pop3" : "imap");
        g_key_file_set_string(kf, g, "entrada_servidor", a->in_server ? a->in_server : "");
        g_key_file_set_integer(kf, g, "entrada_puerto", a->in_port);
        g_key_file_set_string(kf, g, "entrada_seguridad", sec_to(a->in_security));
        g_key_file_set_string(kf, g, "entrada_usuario", a->in_user ? a->in_user : "");
        g_key_file_set_string(kf, g, "smtp_servidor", a->smtp_server ? a->smtp_server : "");
        g_key_file_set_integer(kf, g, "smtp_puerto", a->smtp_port);
        g_key_file_set_string(kf, g, "smtp_seguridad", sec_to(a->smtp_security));
        g_key_file_set_boolean(kf, g, "smtp_autenticacion", a->smtp_auth);
        g_key_file_set_boolean(kf, g, "habilitada", a->enabled);
        g_key_file_set_boolean(kf, g, "smtp_mismo_usuario", a->smtp_same_login);
        g_key_file_set_string(kf, g, "smtp_usuario", a->smtp_user ? a->smtp_user : "");
        g_key_file_set_boolean(kf, g, "recordar_contrasena", a->remember_password);
        g_key_file_set_string(kf, g, "firma", a->signature ? a->signature : "");
        if (a->tls_fpr && *a->tls_fpr)
            g_key_file_set_string(kf, g, "certificado_aceptado", a->tls_fpr);
        if (a->smtp_tls_fpr && *a->smtp_tls_fpr)
            g_key_file_set_string(kf, g, "certificado_smtp_aceptado", a->smtp_tls_fpr);

        if (a->remember_password) {
            if (a->in_password && *a->in_password)
                g_key_file_set_string(pw, g, "entrada", a->in_password);
            if (!a->smtp_same_login && a->smtp_password && *a->smtp_password)
                g_key_file_set_string(pw, g, "smtp", a->smtp_password);
        }
    }

    data = g_key_file_to_data(kf, NULL, NULL);
    ok = write_private(path, data, 0600, err);
    g_free(data);
    if (ok) {
        data = g_key_file_to_data(pw, NULL, NULL);
        ok = write_private(ppath, data, 0600, err);
        memset(data, 0, strlen(data));
        g_free(data);
    }

    g_key_file_free(kf);
    g_key_file_free(pw);
    g_free(dir);
    g_free(path);
    g_free(ppath);
    return ok;
}
