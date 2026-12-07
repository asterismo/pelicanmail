<p align="center"><img src="data/icons/hicolor/128x128/apps/pelicanmail.png" alt="PelicanMail" width="128"></p>

# PelicanMail

*El pelícano lleva tu correo en el buche.*

Cliente de correo liviano, escrito en C con GTK+ 2, en la línea
de Sylpheed y de Evolution 2.x: tres paneles, rápido y sin opciones de más.

Licencia: GNU GPL v3 o posterior (ver `COPYING`).

Solo correo: para chat está **RhinoChat** (XMPP) y para grupos de noticias **TildeNews** (Usenet/NNTP), de la misma familia.

## Estado: etapa 1 (lector local)

- Ventana de tres paneles: carpetas | lista de mensajes / vista previa.
- Lee carpetas **Maildir** (`cur/`, `new/`) y carpetas con archivos `.eml`.
- Asuntos y remitentes decodificados (RFC 2047) en cualquier codificación,
  **emojis incluidos**.
- Cuerpo en texto plano; los mensajes que solo traen HTML se convierten a
  texto, sin motor web.
- **Encabezado compacto**: asunto, remitente y fecha en dos líneas. El
  botón **(+)** despliega De/Para/Cc/Fecha completos; el estado se mantiene
  al cambiar de mensaje.
- **Lista de mensajes ordenable** por adjuntos, firma/cifrado, remitente,
  asunto (ignorando "Re:"/"Fwd:"), fecha o tamaño: clic en el encabezado de
  la columna. El orden elegido se recuerda (`~/.config/pelicanmail/pelicanmail.conf`).
- **Barra lateral de adjuntos** a la derecha del cuerpo del mensaje:
  ícono, nombre y debajo tamaño · tipo. Aparece solo si hay adjuntos y se
  ensancha arrastrando el divisor:
  - **Doble clic** o Enter: abre con la aplicación asociada a su tipo MIME.
    Si no hay ninguna, aparece un diálogo para elegirla entre las instaladas;
    con "Usar siempre" queda guardada (en `~/.config/mimeapps.list`), sin
    escribir comandos.
  - **Clic derecho**: *Abrir*, *Abrir con ▸*, *Guardar como…*.
  - Botones chicos: abrir, guardar como y guardar todos en una carpeta.
  - Pide confirmación antes de abrir adjuntos ejecutables.
- Detecta mensajes firmados o cifrados (PGP/MIME y PGP inline) y lo avisa
  con una barra amarilla. El descifrado llega en la etapa 2.

## Dependencias

| Paquete | Versión mínima | Slackware 15 |
|---|---|---|
| GTK+ 2 | 2.24 | `gtk+2` (serie l) |
| GMime | 3.2 | `gmime` (serie l); si no lo tenés, está en SlackBuilds.org |
| GLib/GIO | 2.52 | incluido |

Para comprobarlas:

```sh
pkg-config --modversion gtk+-2.0 gmime-3.0
```

## Compilar y probar

```sh
make
make samples                       # crea correos de prueba en tests/samples/
./pelicanmail tests/samples
```

Uso:

```
pelicanmail                 # abre ~/Mail si existe
pelicanmail ~/Mail          # una carpeta (Maildir o .eml)
pelicanmail msg1.eml ...    # mensajes sueltos
```

Instalar: `make install` (prefijo `/usr/local`; se cambia con `PREFIX=/usr`).
Instala también el lanzador `.desktop` y el ícono en todos los tamaños.
Para desinstalar: `make uninstall`.

### Emojis

GTK2 dibuja los emojis con Pango, así que hace falta una fuente que los
tenga: *Noto Emoji* o *Noto Color Emoji*, o *Symbola*. Si en vez de emojis
ves cuadraditos, el problema es de fuentes, no del programa.

## Plan

1. ~~Lector local: Maildir/.eml, asuntos con emojis, adjuntos, orden~~ ✔
2. OpenPGP con GPGME (vía GMime): descifrar PGP/MIME e inline, verificar
   firmas, indicador verde/amarillo/rojo
3. IMAP4 con libetpan: TLS/STARTTLS, caché en SQLite, IDLE
4. Redactar y enviar (SMTP): firmar y cifrar al enviar
5. Varias cuentas, POP3

La red irá siempre en hilos aparte para no bloquear la interfaz.

## Estructura

```
data/           ícono y lanzador .desktop: pixel art en 16, 24 y 48 px,
                vectorial en 22, 32, 64, 128, 256 px y escalable
src/main.c      arranque, argumentos
src/mainwin.c   ventana principal, árbol de carpetas, lista de mensajes
src/msgview.c   vista del mensaje, barra de cifrado, barra de adjuntos
src/message.c   GMime: carga, cuerpo, adjuntos, detección PGP, HTML→texto
src/attach.c    guardar, extraer a temporal, abrir con la app asociada
tests/          generador de correos de prueba (make samples)
```

Los adjuntos que se abren se copian como solo lectura en
`~/.cache/pelicanmail/adjuntos-*`. Esas copias se borran al iniciar la sesión
siguiente.
