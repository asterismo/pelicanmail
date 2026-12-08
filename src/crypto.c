/* crypto.c - OpenPGP: descifrar y verificar firmas
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include "crypto.h"
#include "message.h"
#include "i18n.h"

/* ---------- firmas ---------- */

static const char *
trust_name(GMimeTrust t)
{
    switch (t) {
    case GMIME_TRUST_ULTIMATE: return _("ultimate");
    case GMIME_TRUST_FULL:     return _("full");
    case GMIME_TRUST_MARGINAL: return _("marginal");
    case GMIME_TRUST_NEVER:    return _("none");
    default:                   return _("unknown");
    }
}

/* ID corto (16 dígitos) aunque GPGME devuelva la huella entera */
static const char *
short_id(const char *kid)
{
    size_t n = kid ? strlen(kid) : 0;
    return n > 16 ? kid + n - 16 : kid;
}

static char *
who(GMimeCertificate *cert)
{
    const char *name = cert ? g_mime_certificate_get_name(cert) : NULL;
    const char *email = cert ? g_mime_certificate_get_email(cert) : NULL;
    const char *kid = cert ? g_mime_certificate_get_key_id(cert) : NULL;

    if (name && email)
        return g_strdup_printf("%s <%s>", name, email);
    if (name || email)
        return g_strdup(name ? name : email);
    if (kid)
        return g_strdup_printf(_("the key 0x%s"), short_id(kid));
    return g_strdup(_("an unknown key"));
}

/* Evalúa una firma: estado, resumen de una línea y detalle */
static SigState
eval_signature(GMimeSignature *sig, char **summary, char **detail)
{
    GMimeSignatureStatus st = g_mime_signature_get_status(sig);
    GMimeCertificate    *cert = g_mime_signature_get_certificate(sig);
    GMimeTrust           trust = cert ? g_mime_certificate_get_trust(cert) : GMIME_TRUST_UNKNOWN;
    const char          *fpr = cert ? g_mime_certificate_get_fingerprint(cert) : NULL;
    const char          *kid = cert ? g_mime_certificate_get_key_id(cert) : NULL;
    gint64               created = (gint64) g_mime_signature_get_created(sig);   /* _created64 recién en GMime 3.2.8 */
    char                *signer = who(cert);
    char                *when = NULL;
    SigState             state;

    if (created > 0) {
        GDateTime *dt = g_date_time_new_from_unix_local(created);
        when = g_date_time_format(dt, "%Y-%m-%d %H:%M");
        g_date_time_unref(dt);
    }

    if (st & GMIME_SIGNATURE_STATUS_RED) {
        state = SIG_BAD;
        *summary = g_strdup_printf(_("INVALID signature! The message was "
                                     "modified or the signature does not "
                                     "match (signer: %s)."), signer);
    } else if (st & GMIME_SIGNATURE_STATUS_KEY_REVOKED) {
        state = SIG_BAD;
        *summary = g_strdup_printf(_("Signed with a REVOKED key: %s."), signer);
    } else if (st & GMIME_SIGNATURE_STATUS_KEY_MISSING) {
        state = SIG_UNVERIFIED;
        *summary = g_strdup_printf(_("The signature cannot be checked: the "
                                     "public key 0x%s is missing. Import "
                                     "it to verify it."),
                                   kid ? short_id(kid) : "?");
    } else if (st & GMIME_SIGNATURE_STATUS_SYS_ERROR) {
        state = SIG_ERROR;
        *summary = g_strdup(_("The signature could not be checked (GnuPG error)."));
    } else if (st & (GMIME_SIGNATURE_STATUS_KEY_EXPIRED | GMIME_SIGNATURE_STATUS_SIG_EXPIRED)) {
        state = SIG_UNVERIFIED;
        *summary = g_strdup_printf(_("Correct signature from %s, but %s has expired."), signer,
                                   (st & GMIME_SIGNATURE_STATUS_KEY_EXPIRED) ? "clave" : "firma");
    } else if ((st & (GMIME_SIGNATURE_STATUS_VALID | GMIME_SIGNATURE_STATUS_GREEN)) &&
               trust >= GMIME_TRUST_MARGINAL) {
        state = SIG_GOOD;
        *summary = g_strdup_printf(_("Valid signature from %s."), signer);
    } else {
        /* la firma matemáticamente está bien, pero nadie certificó la clave */
        state = SIG_UNVERIFIED;
        *summary = g_strdup_printf(_("Correct signature from %s, but the "
                                     "key is not verified (trust %s)."), signer, trust_name(trust));
    }

    *detail = g_strdup_printf(_("Signer: %s\nFingerprint: %s\nSigned: %s\nKey trust: %s"),
                              signer, fpr ? fpr : _("(unknown)"), when ? when : _("(no date)"),
                              trust_name(trust));
    g_free(signer);
    g_free(when);
    return state;
}

/* Con varias firmas manda la peor */
static int
severity(SigState s)
{
    switch (s) {
    case SIG_BAD:        return 4;
    case SIG_ERROR:      return 3;
    case SIG_UNVERIFIED: return 2;
    case SIG_GOOD:       return 1;
    default:             return 0;
    }
}

static void
take_signatures(CryptoInfo *ci, GMimeSignatureList *list, GError *err)
{
    int i, n;

    if (!list || g_mime_signature_list_length(list) == 0) {
        if (err) {
            ci->sig_state = SIG_ERROR;
            g_free(ci->sig_summary);
            ci->sig_summary = g_strdup_printf(_("The signature could not be checked: %s"),
                                              err->message);
        }
        return;
    }
    n = g_mime_signature_list_length(list);
    for (i = 0; i < n; i++) {
        char    *sum = NULL, *det = NULL;
        SigState s = eval_signature(g_mime_signature_list_get_signature(list, i), &sum, &det);
        if (severity(s) >= severity(ci->sig_state)) {
            ci->sig_state = s;
            g_free(ci->sig_summary);
            ci->sig_summary = sum;
        } else {
            g_free(sum);
        }
        if (ci->sig_detail) {
            char *both = g_strconcat(ci->sig_detail, "\n\n", det, NULL);
            g_free(ci->sig_detail);
            g_free(det);
            ci->sig_detail = both;
        } else {
            ci->sig_detail = det;
        }
    }
}

static void
take_recipients(CryptoInfo *ci, GMimeDecryptResult *res)
{
    GMimeCertificateList *rl = res ? g_mime_decrypt_result_get_recipients(res) : NULL;
    GString              *s;
    int                   i, n;

    if (!rl || (n = g_mime_certificate_list_length(rl)) == 0)
        return;
    s = g_string_new(NULL);
    for (i = 0; i < n; i++) {
        GMimeCertificate *c = g_mime_certificate_list_get_certificate(rl, i);
        const char       *kid = g_mime_certificate_get_key_id(c);
        if (s->len)
            g_string_append(s, ", ");
        g_string_append_printf(s, "0x%s", kid ? short_id(kid) : "?");
    }
    ci->recipients = g_string_free(s, FALSE);
}

static void
set_decrypt_error(CryptoInfo *ci, GError *err)
{
    const char *m = err ? err->message : _("unknown reason");

    /* los mensajes de GPGME pueden ser crípticos: traducir los comunes */
    if (err && (strstr(m, "No secret key") || strstr(m, "No hay clave secreta")))
        ci->decrypt_error = g_strdup(_("You don't have the private key "
                                       "this message was encrypted for."));
    else if (err && (strstr(m, "Operation cancelled") || strstr(m, "cancel")))
        ci->decrypt_error = g_strdup(_("The passphrase request was cancelled."));
    else if (err && (strstr(m, "No data") || strstr(m, "No hay datos")))
        ci->decrypt_error = g_strdup(_("The encrypted block is damaged or incomplete."));
    else if (err && (strstr(m, "Bad passphrase") || strstr(m, "frase")))
        ci->decrypt_error = g_strdup(_("The passphrase is not correct."));
    else
        ci->decrypt_error = g_strdup_printf(_("Could not decrypt: %s"), m);
}

/* ---------- PGP inline ---------- */

static void
process_inline(CryptoInfo *ci, GMimeObject *root)
{
    GMimeObject     *body = msg_find_body(root, NULL);
    GMimePart       *part;
    GMimeOpenPGPData kind;
    GError          *err = NULL;

    if (!body || !GMIME_IS_PART(body))
        return;
    part = GMIME_PART(body);
    kind = g_mime_part_get_openpgp_data(part);

    if (kind == GMIME_OPENPGP_DATA_NONE) {
        /* por si el analizador no lo marcó: mirar el texto */
        char *txt = g_mime_text_part_get_text(GMIME_TEXT_PART(part));
        if (txt && strstr(txt, "-----BEGIN PGP MESSAGE-----"))
            kind = GMIME_OPENPGP_DATA_ENCRYPTED;
        else if (txt && strstr(txt, "-----BEGIN PGP SIGNED MESSAGE-----"))
            kind = GMIME_OPENPGP_DATA_SIGNED;
        g_free(txt);
        if (kind != GMIME_OPENPGP_DATA_NONE)
            g_mime_part_set_openpgp_data(part, kind);
    }

    if (kind == GMIME_OPENPGP_DATA_ENCRYPTED) {
        GMimeDecryptResult *res;
        ci->inline_pgp = TRUE;
        ci->encrypted = TRUE;
        res = g_mime_part_openpgp_decrypt(part, GMIME_DECRYPT_NONE, NULL, &err);
        if (res) {
            ci->decrypted = TRUE;
            take_recipients(ci, res);
            take_signatures(ci, g_mime_decrypt_result_get_signatures(res), NULL);
            g_object_unref(res);
        } else {
            set_decrypt_error(ci, err);
        }
    } else if (kind == GMIME_OPENPGP_DATA_SIGNED) {
        GMimeSignatureList *sigs;
        ci->inline_pgp = TRUE;
        sigs = g_mime_part_openpgp_verify(part, GMIME_VERIFY_NONE, &err);
        take_signatures(ci, sigs, err);
        if (sigs)
            g_object_unref(sigs);
    }
    g_clear_error(&err);
}

/* ---------- entrada principal ---------- */

CryptoInfo *
crypto_process(GMimeMessage *msg)
{
    CryptoInfo  *ci = g_new0(CryptoInfo, 1);
    GMimeObject *cur = g_mime_message_get_mime_part(msg);
    GMimeObject *owned = NULL;   /* contenido descifrado (nuestro) */
    int          depth;

    /* PGP/MIME: puede venir firmado dentro de cifrado; se desarma por capas */
    for (depth = 0; cur && depth < 4; depth++) {
        GError *err = NULL;

        if (GMIME_IS_MULTIPART_ENCRYPTED(cur)) {
            GMimeDecryptResult *res = NULL;
            GMimeObject        *dec;

            ci->encrypted = TRUE;
            dec = g_mime_multipart_encrypted_decrypt(GMIME_MULTIPART_ENCRYPTED(cur),
                                                     GMIME_DECRYPT_NONE, NULL, &res, &err);
            if (!dec) {
                set_decrypt_error(ci, err);
                g_clear_error(&err);
                if (res)
                    g_object_unref(res);
                break;
            }
            ci->decrypted = TRUE;
            take_recipients(ci, res);
            if (res) {
                take_signatures(ci, g_mime_decrypt_result_get_signatures(res), NULL);
                g_object_unref(res);
            }
            if (owned)
                g_object_unref(owned);
            owned = dec;
            cur = dec;
        } else if (GMIME_IS_MULTIPART_SIGNED(cur)) {
            GMimeSignatureList *sigs;
            GMimeObject        *content;

            sigs = g_mime_multipart_signed_verify(GMIME_MULTIPART_SIGNED(cur),
                                                  GMIME_VERIFY_NONE, &err);
            take_signatures(ci, sigs, err);
            g_clear_error(&err);
            if (sigs)
                g_object_unref(sigs);
            content = g_mime_multipart_get_part(GMIME_MULTIPART(cur),
                                                GMIME_MULTIPART_SIGNED_CONTENT);
            if (content) {
                g_object_ref(content);
                if (owned)
                    g_object_unref(owned);
                owned = content;
                cur = content;
            }
            break;
        } else {
            break;
        }
    }

    ci->content = owned;   /* ya tiene su referencia */

    /* PGP inline dentro de lo que se va a mostrar */
    if (!(ci->encrypted && !ci->decrypted))
        process_inline(ci, ci->content ? ci->content : g_mime_message_get_mime_part(msg));

    return ci;
}

void
crypto_info_free(CryptoInfo *ci)
{
    if (!ci)
        return;
    g_free(ci->decrypt_error);
    g_free(ci->recipients);
    g_free(ci->sig_summary);
    g_free(ci->sig_detail);
    if (ci->content)
        g_object_unref(ci->content);
    g_free(ci);
}
