/* account.h - cuentas de correo: modelo, almacenamiento y autodetección
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_ACCOUNT_H
#define PELICANMAIL_ACCOUNT_H

#include <glib.h>

typedef enum { PROTO_IMAP = 0, PROTO_POP3 } AccountProto;
typedef enum { SEC_SSL = 0, SEC_STARTTLS, SEC_NONE } AccountSecurity;

typedef struct {
    char            *id;           /* "cuenta-1": clave interna estable */
    char            *name;         /* nombre visible de la cuenta */
    char            *fullname;     /* nombre del remitente */
    char            *email;
    gboolean         is_default;
    gboolean         enabled;      /* FALSE: no se conecta ni se revisa */

    AccountProto     in_proto;
    char            *in_server;
    int              in_port;
    AccountSecurity  in_security;
    char            *in_user;

    char            *smtp_server;
    int              smtp_port;
    AccountSecurity  smtp_security;
    gboolean         smtp_auth;
    gboolean         smtp_same_login;  /* usar usuario y contraseña de entrada */
    char            *smtp_user;

    gboolean         remember_password;
    char            *in_password;      /* en memoria; se guardan aparte */
    char            *smtp_password;

    char            *signature;
    char            *tls_fpr;          /* huella SHA-256 de un certificado
                                          que el usuario aceptó a mano */
    char            *smtp_tls_fpr;     /* ídem, del servidor de envío */
} Account;

Account   *account_new(void);
Account   *account_copy(const Account *a);
void       account_free(Account *a);

/* Lista global de cuentas (GPtrArray de Account*) */
GPtrArray *accounts_get(void);
void       accounts_load(void);
gboolean   accounts_save(GError **err);
void       accounts_add(Account *a);          /* toma posesión */
void       accounts_remove(Account *a);
void       accounts_set_default(Account *a);
Account   *accounts_default(void);
gboolean   accounts_any_enabled(void);
gboolean   accounts_move(Account *a, int delta);
char      *accounts_new_id(void);

/* Completa servidores, puertos y usuario a partir de la dirección.
 * Devuelve el nombre del proveedor reconocido o NULL si adivinó. */
const char *account_guess_servers(Account *a);

/* Aviso específico del proveedor (p. ej. contraseñas de aplicación) */
const char *account_provider_note(const char *email);

int        account_default_port(gboolean smtp, AccountProto proto, AccountSecurity sec);
const char *account_proto_name(AccountProto p);

/* Rutas de los archivos (nuevas) */
char      *accounts_config_path(void);
char      *accounts_passwords_path(void);

#endif
