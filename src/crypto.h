/* crypto.h - OpenPGP: descifrar y verificar firmas (vía GMime + GPGME)
 *
 * Soporta PGP/MIME (multipart/encrypted, multipart/signed, y firmado
 * dentro de cifrado) y PGP inline (bloques -----BEGIN PGP ...----- en el
 * texto). La frase de la clave la pide gpg-agent con su pinentry.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_CRYPTO_H
#define PELICANMAIL_CRYPTO_H

#include <gmime/gmime.h>

typedef enum {
    SIG_NONE = 0,     /* sin firma */
    SIG_GOOD,         /* verde: firma válida de una clave verificada */
    SIG_UNVERIFIED,   /* amarillo: firma correcta pero clave no verificada,
                         o no se tiene la clave pública */
    SIG_BAD,          /* rojo: firma inválida, clave revocada */
    SIG_ERROR         /* no se pudo comprobar (error del sistema) */
} SigState;

typedef struct {
    gboolean     encrypted;      /* el mensaje venía cifrado */
    gboolean     decrypted;      /* ... y se pudo descifrar */
    char        *decrypt_error;
    char        *recipients;     /* claves para las que estaba cifrado */

    SigState     sig_state;
    char        *sig_summary;    /* una línea, para la barra */
    char        *sig_detail;     /* huella, fecha, etc. (tooltip) */

    gboolean     inline_pgp;
    GMimeObject *content;        /* lo que hay que mostrar (con ref);
                                    NULL = la parte MIME del mensaje */
} CryptoInfo;

/* Descifra y verifica lo que haga falta. Nunca devuelve NULL. Puede
 * modificar partes de texto del mensaje (PGP inline queda en claro). */
CryptoInfo *crypto_process(GMimeMessage *msg);
void        crypto_info_free(CryptoInfo *ci);

#endif
