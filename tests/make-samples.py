#!/usr/bin/env python3
"""Genera correos de prueba para PelicanMail en tests/samples/ (Maildir + .eml).

Uso: python3 tests/make-samples.py [DESTINO]
"""
import os
import sys
import base64
import zlib
import struct
from email.message import EmailMessage
from email.mime.multipart import MIMEMultipart
from email.mime.text import MIMEText
from email.mime.application import MIMEApplication
from email.header import Header
from email.encoders import encode_7or8bit
from email.utils import formatdate, make_msgid

dest = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "samples")
inbox = os.path.join(dest, "Entrada")
archive = os.path.join(dest, "Archivo")
for d in ("cur", "new", "tmp"):
    os.makedirs(os.path.join(inbox, d), exist_ok=True)
os.makedirs(archive, exist_ok=True)

T0 = 1796000000  # fecha base


def tiny_png():
    raw = b"".join(b"\x00" + bytes([200, 120, 40] * 8) for _ in range(8))
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def tiny_pdf():
    return (b"%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n"
            b"2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n"
            b"3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]>>endobj\n"
            b"trailer<</Root 1 0 R>>\n%%EOF\n")


def headers(m, frm, subj, n, to="Yo <yo@ejemplo.uy>"):
    m["From"] = frm
    m["To"] = to
    m["Subject"] = subj
    m["Date"] = formatdate(T0 + n * 3600, localtime=False)
    m["Message-ID"] = make_msgid(domain="ejemplo.uy")


def save(m, folder, name, maildir=True):
    sub = os.path.join(folder, "cur") if maildir else folder
    with open(os.path.join(sub, name), "wb") as f:
        f.write(m.as_bytes())


# 1. Asunto con emojis codificado RFC 2047 (base64 UTF-8)
m = EmailMessage()
headers(m, "Ana Pérez <ana@ejemplo.uy>",
        Header("🔭 Observación de Júpiter esta noche 🪐✨", "utf-8").encode(), 1)
m.set_content("Hola!\n\nEl seeing pinta bueno para las 23 h. ¿Sacamos el refractor?\n\nAna 😀\n")
save(m, inbox, "1.eml:2,S")

# 2. Adjuntos: PDF declarado como octet-stream, PNG, y un .sh
m = MIMEMultipart()
headers(m, "Observatorio <info@observatorio.example>", "Informe mensual con adjuntos", 2)
m["Cc"] = "Lista Astro <astro@lista.example>"
m.attach(MIMEText("Adjunto el informe y una imagen.\n\nSaludos.\n", "plain", "utf-8"))
a = MIMEApplication(tiny_pdf(), "octet-stream")
a.add_header("Content-Disposition", "attachment", filename="informe-noviembre.pdf")
m.attach(a)
a = MIMEApplication(tiny_png(), "png")
a.replace_header("Content-Type", "image/png")
a.add_header("Content-Disposition", "attachment", filename="júpiter_2026-11-30.png")
m.attach(a)
a = MIMEApplication(b"#!/bin/sh\necho hola\n", "x-shellscript")
a.add_header("Content-Disposition", "attachment", filename="instalar.sh")
m.attach(a)
save(m, inbox, "2.eml:2,S")

# 3. Solo HTML
m = EmailMessage()
headers(m, "Boletín <news@boletin.example>", "Novedades &amp; eventos de diciembre", 3)
m.set_content("<html><head><style>p{color:red}</style></head><body>"
              "<h1>Lluvia de Gemínidas</h1><p>Máximo el <b>14 de diciembre</b> &mdash; "
              "hasta 120 meteoros/hora.</p><ul><li>Lugar: Rocha</li><li>Hora: 23:00</li></ul>"
              "<p>Precio &euro;0 &amp; entrada libre</p></body></html>", subtype="html")
save(m, inbox, "3.eml:2,S")

# 4. PGP inline cifrado
m = EmailMessage()
headers(m, "Bruno <bruno@ejemplo.uy>", "Datos privados", 4)
m.set_content("-----BEGIN PGP MESSAGE-----\n\nhQEMA1b2c3d4e5f6ZZZ...\n=abcd\n-----END PGP MESSAGE-----\n")
save(m, inbox, "4.eml:2,S")

# 5. PGP/MIME cifrado
m = MIMEMultipart("encrypted", protocol="application/pgp-encrypted")
headers(m, "Carla <carla@ejemplo.uy>", "Re: coordenadas", 5)
c = MIMEApplication(b"Version: 1\n", "pgp-encrypted", _encoder=encode_7or8bit)
m.attach(c)
c = MIMEApplication(b"-----BEGIN PGP MESSAGE-----\n\nhQEMAxxx\n-----END PGP MESSAGE-----\n",
                    "octet-stream", _encoder=encode_7or8bit)
c.add_header("Content-Disposition", "inline", filename="encrypted.asc")
m.attach(c)
save(m, inbox, "5.eml:2,S")

# 6. PGP/MIME firmado
m = MIMEMultipart("signed", protocol="application/pgp-signature", micalg="pgp-sha256")
headers(m, "Diego <diego@ejemplo.uy>", "Release de Uranographia 1.2", 6)
m.attach(MIMEText("Ya está publicada la versión 1.2.\n", "plain", "utf-8"))
s = MIMEApplication(b"-----BEGIN PGP SIGNATURE-----\n\niQEz...\n-----END PGP SIGNATURE-----\n",
                    "pgp-signature", _encoder=encode_7or8bit)
s.add_header("Content-Disposition", "attachment", filename="signature.asc")
m.attach(s)
save(m, inbox, "6.eml:2,S")

# 7. Asunto en ISO-8859-1 quoted-printable, cuerpo latin-1
m = MIMEText("Reunión el miércoles en el salón.\n", "plain", "iso-8859-1")
headers(m, "=?iso-8859-1?q?Jos=E9_Mart=EDnez?= <jose@ejemplo.uy>",
        "=?iso-8859-1?q?Reuni=F3n_del_mi=E9rcoles?=", 7)
save(m, archive, "reunion.eml", maildir=False)

# 8. multipart/alternative (texto + HTML)
m = EmailMessage()
headers(m, "Elena <elena@ejemplo.uy>", "Fotos de la Luna 🌕", 8)
m.set_content("Versión en texto: mirá las fotos de anoche.\n")
m.add_alternative("<p>Versión <b>HTML</b>: mirá las fotos de anoche.</p>", subtype="html")
save(m, archive, "luna.eml", maildir=False)

# 9. Muchos adjuntos (para probar el desplazamiento del subpanel)
m = MIMEMultipart()
headers(m, "Fernanda <fer@ejemplo.uy>", "Fotos de la star party en Rocha", 9)
m.attach(MIMEText("Van todas las fotos y el PDF con el listado.\n", "plain", "utf-8"))
for k in range(1, 6):
    a = MIMEApplication(tiny_png() * k, "png")
    a.replace_header("Content-Type", "image/png")
    a.add_header("Content-Disposition", "attachment", filename=f"rocha_{k:02d}.png")
    m.attach(a)
a = MIMEApplication(tiny_pdf(), "pdf")
a.add_header("Content-Disposition", "attachment", filename="listado-de-objetos.pdf")
m.attach(a)
save(m, inbox, "9.eml:2,S")

print("Muestras generadas en", dest)
