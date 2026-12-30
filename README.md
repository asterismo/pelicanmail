<p align="center"><img src="data/icons/hicolor/128x128/apps/pelicanmail-logo.png" alt="PelicanMail" width="128"></p>

# PelicanMail

*El pelícano lleva tu correo en el buche.* — *A lightweight GTK2 mail
client in C, Sylpheed-style, with OpenPGP.*

Cliente de correo liviano, escrito en C con GTK+ 2, en la línea
de Sylpheed y de Evolution 2.x: tres paneles, rápido y sin opciones de más.

Solo correo: para chat está **RhinoChat** (XMPP) y para grupos de noticias
**OtterNews** (Usenet/NNTP).

## La familia

Ocho programas chicos y rápidos en C con GTK+ 2, con el mismo aspecto, el
mismo instalador y las mismas traducciones. Andan bien en máquinas viejas y
en Slackware 15.0 de 32 bits. Los logos son del mismo juego, en estilo
GNUstep / WindowMaker: cada animal, de perfil, con su objeto. En la barra
de tareas y en el dock, el ícono muestra lo que hace cada programa, con su
forma y su color para reconocerlo de un vistazo, y el animalito chico. La barra de herramientas
(RhinoChat no tiene, como Pidgin) se ve igual en todos: normal, con los íconos y el nombre abajo, o compacta,
solo con íconos chicos (*Ver → Barra de herramientas compacta*, *Ctrl+Alt+H*).

| Logo | Ícono | Programa | Para qué |
|---|---|---|---|
| <img src="https://raw.githubusercontent.com/asterismo/lynxview/main/data/icons/hicolor/48x48/apps/lynxview-logo.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/lynxview/main/data/icons/hicolor/32x32/apps/lynxview.png" width="32" alt=""> | [**LynxView**](https://github.com/asterismo/lynxview) | visor de imágenes al estilo IrfanView |
| <img src="https://raw.githubusercontent.com/asterismo/rhinochat/main/data/icons/rhinochat-logo-48.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/rhinochat/main/data/icons/rhinochat-32.png" width="32" alt=""> | [**RhinoChat**](https://github.com/asterismo/rhinochat) | mensajería XMPP (Jabber) al estilo Pidgin |
| <img src="https://raw.githubusercontent.com/asterismo/pelicanmail/main/data/icons/hicolor/48x48/apps/pelicanmail-logo.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/pelicanmail/main/data/icons/hicolor/32x32/apps/pelicanmail.png" width="32" alt=""> | [**PelicanMail**](https://github.com/asterismo/pelicanmail) | correo al estilo Sylpheed, con OpenPGP |
| <img src="https://raw.githubusercontent.com/asterismo/otternews/main/data/icons/hicolor/48x48/apps/otternews-logo.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/otternews/main/data/icons/hicolor/32x32/apps/otternews.png" width="32" alt=""> | [**OtterNews**](https://github.com/asterismo/otternews) | grupos de noticias (Usenet/NNTP) leídos como un foro |
| <img src="https://raw.githubusercontent.com/asterismo/crowfiler/main/data/icons/hicolor/48x48/apps/crowfiler-logo.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/crowfiler/main/data/icons/hicolor/32x32/apps/crowfiler.png" width="32" alt=""> | [**CrowFiler**](https://github.com/asterismo/crowfiler) | archivos, a medio camino entre ROX-Filer y PCManFM |
| <img src="https://raw.githubusercontent.com/asterismo/owledit/main/data/icons/hicolor/48x48/apps/owledit-logo.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/owledit/main/data/icons/hicolor/32x32/apps/owledit.png" width="32" alt=""> | [**OwlEdit**](https://github.com/asterismo/owledit) | editor de texto al estilo Geany, con edición en varias columnas |
| <img src="https://raw.githubusercontent.com/asterismo/dogreader/main/data/icons/hicolor/48x48/apps/dogreader-logo.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/dogreader/main/data/icons/hicolor/32x32/apps/dogreader.png" width="32" alt=""> | [**DogReader**](https://github.com/asterismo/dogreader) | lector de PDF liviano, para leer y corregir con comentarios |
| <img src="https://raw.githubusercontent.com/asterismo/batradio/main/data/icons/hicolor/48x48/apps/batradio-logo.png" width="32" alt=""> | <img src="https://raw.githubusercontent.com/asterismo/batradio/main/data/icons/hicolor/32x32/apps/batradio.png" width="32" alt=""> | [**BatRadio**](https://github.com/asterismo/batradio) | radio por internet, al estilo Goodvibes |

Todos se compilan con `make`, se instalan con `make install` y traen
SlackBuild; los que ya tienen `./install.sh` y `./uninstall.sh` los usan
igual.

## Qué hace (versión 0.3.0)

- **Dos diseños** (*Ver*): clásico (lista arriba, mensaje abajo) o
  **3 columnas** (carpetas | lista | mensaje), con la lista en filas de dos
  líneas. La **vista previa se puede ocultar** (F8) para ver solo la lista;
  entonces el doble clic abre el mensaje en su propia ventana. Se recuerda
  el diseño y la posición de los divisores. En 3 columnas los adjuntos van
  en una franja debajo del texto del mensaje.
- **Árbol de carpetas** con íconos propios estilo Sylpheed: la cuenta
  (buzón), la Entrada (bandeja), Enviados, Borradores, Cola, Papelera y Spam
  tienen su ícono; las carpetas del usuario, la carpeta azul. Cada cuenta o
  carpeta con subcarpetas se pliega con su **triángulo**, y lo plegado se
  recuerda. *Ver → Densidad del árbol*: normal (22 px), compacta (20 px) o
  muy compacta (18 px, la de por defecto), para que entren más carpetas. Las cuentas se **reordenan** con
  clic derecho en la cuenta (*Subir / Bajar*) o en *Cuentas*.
- **Todas las Entradas juntas** (botón *Todas las Entradas* o *Ver*): una
  fila arriba del árbol con las Entradas de todas las cuentas habilitadas en
  una sola lista, con una columna que dice de qué cuenta es cada mensaje.
  Leer, marcar, responder, mover y borrar van a la cuenta de cada mensaje.
- **Enlaces subrayados y clicables** en el cuerpo del mensaje (`http://`,
  `https://`, `ftp://`, `www.` y direcciones de correo): el cursor se vuelve
  una mano, el globo muestra la dirección, el clic la abre en el navegador
  y una dirección de correo abre la ventana de redacción. Las citas (`>`)
  se colorean por nivel.
- **Texto plano en fuente monoespaciada** (*Ver*, activado de fábrica): los
  mensajes se leen y se escriben en la fuente elegida en *Ver → Fuente del
  texto plano…* (familia, estilo y tamaño; por defecto *Monospace 10*).
- **Correos en HTML**: cuando un mensaje trae HTML aparece una barra arriba
  del texto con los botones **Texto** y **HTML**. La versión HTML se dibuja
  en la propia ventana (negritas, títulos, listas, tablas, citas, enlaces e
  **imágenes incrustadas** `cid:`), sin motor web. Las **imágenes de
  internet no se cargan** (privacidad: el remitente podría saber que abriste
  el mensaje); la barra dice cuántas hay y se ve su texto alternativo. Los
  píxeles espía de 1×1 no se cuentan. **Abrir en el navegador** muestra el
  mensaje tal como fue diseñado. Si el mensaje trae solo HTML y el modo
  texto plano está activo, se muestra convertido a texto con las
  direcciones de los enlaces entre `< >`. *Ver → Mostrar HTML cuando el
  mensaje lo tenga* lo elige de entrada.
- **Enviados, Borradores y Cola** muestran la columna **Para** (los
  destinatarios) en lugar de *De*, que siempre sería uno mismo.
- **Recibir** (botón o *Ver → Recibir de todas las cuentas*, Ctrl+Mayús+L)
  revisa la Entrada de todas las cuentas habilitadas (y la carpeta abierta).
  Una **barra de avance** abajo a la derecha muestra cuántas cuentas van
  (1/3, 2/3…), qué cuenta se está revisando y en qué paso está (conectando,
  bajando encabezados o mensajes). Al terminar dice si hubo errores. F5
  (*Recargar carpeta*) sigue revisando solo la carpeta abierta.
- **Registro de conexiones** (*Ver → Registro de conexiones*): una ventana
  con los comandos IMAP y SMTP que se mandan (→), las respuestas de los
  servidores (←), la negociación TLS (versión y cifrado) y los errores, con
  la hora y la cuenta. Sirve para averiguar por qué un servidor no conecta.
  Se puede ver solo los errores, limpiar y guardar en un archivo de texto.
  **Nunca registra contraseñas** (`AUTHENTICATE PLAIN ********`) ni el
  contenido de los mensajes (de un APPEND o un DATA queda solo el tamaño).
  Guarda las últimas 5000 líneas, solo en memoria.
- **Mudarse de PC**: *Archivo → Exportar todo…* guarda en un solo archivo
  las cuentas, preferencias, certificados aceptados, la libreta y (si se
  quiere) la copia local de los mensajes, para no volver a bajarlos.
  - Las **contraseñas** van solo si se pide, y entonces el archivo va
    siempre **cifrado** con una frase (GnuPG, AES-256). Sin contraseñas
    también se puede cifrar; la PC nueva las pide al conectar.
  - En la PC nueva: *Archivo → Importar…* (o el botón del mensaje de
    bienvenida). Lo que hubiera se guarda aparte (`~/.config/pelicanmail.antes-FECHA`)
    y PelicanMail se reinicia con los datos importados.
  - A mano, sin PelicanMail: `gpg -d respaldo.tar.gz.gpg | tar xz`
    (adentro hay `config/` y `datos/`, y un `LEEME.txt`).
  - tar y gpg corren aparte: una caché de varios GB no pasa por la
    memoria del programa. La frase va por un descriptor, nunca en la
    línea de comandos.
- **Una sola ventana**: si se abre PelicanMail otra vez (desde el menú o
  con un `.eml`), se trae al frente la que ya estaba abierta.
- Lee carpetas **Maildir** (`cur/`, `new/`), carpetas **MH** como las de
  Sylpheed (`~/Mail/inbox/1, 2, 3…`) y carpetas con archivos `.eml`.
- **Carpetas grandes sin esperas**: como Sylpheed, cada carpeta tiene un
  **índice** con remitente, asunto, fecha, tamaño, adjuntos y cifrado de
  cada mensaje. La primera vez se leen todos los mensajes; después se lee
  solo el índice y los mensajes nuevos. Una carpeta de 36 mil mensajes se
  abre en una fracción de segundo. La lectura va en un hilo aparte, así que
  la ventana nunca se traba, y la lista tiene filas de alto fijo para que
  el scroll sea fluido. Los índices de las cuentas IMAP van en su caché; los
  de las carpetas locales, en `~/.cache/pelicanmail/indices/` (no se escribe
  nada en tus carpetas). Borrarlos es seguro: se vuelven a armar.
- Asuntos y remitentes decodificados (RFC 2047) en cualquier codificación,
  **emojis incluidos**.
- Cuerpo en texto plano; los mensajes que solo traen HTML se convierten a
  texto, sin motor web.
- **Encabezado compacto**: asunto, remitente y fecha en dos líneas; al lado
  del remitente, en gris y en el mismo renglón, los nombres de **Para** y
  **Cc** (recortados si no entran; el globo muestra las direcciones). El
  botón **(+)** despliega De/Para/Cc/Fecha completos; el estado se mantiene
  al cambiar de mensaje.
- **Lista de mensajes ordenable** por importante, respondido, adjuntos,
  firma/cifrado, asunto (ignorando "Re:"/"Fwd:"), remitente, fecha o tamaño:
  clic en el encabezado de la columna. Las columnas se **reordenan
  arrastrando** el encabezado. El orden elegido se recuerda
  (`~/.config/pelicanmail/pelicanmail.conf`). Los íconos de adjunto
  (clip), cifrado (candado) y firma (sello) están dibujados en pixel art
  dentro del programa: se ven igual con cualquier tema.
- **Filtrar la lista** (cuadro *Filtrar* arriba de los mensajes, o
  Ctrl+F): muestra solo los mensajes que tienen ese texto. Las casillas a
  su derecha eligen dónde buscar: asunto, remitente, destinatarios (Para y
  Cc) y contenido. En cuentas IMAP el contenido lo busca el servidor; en carpetas
  locales se lee cada mensaje (más lento en carpetas muy grandes). Mientras
  hay un filtro el cuadro se pinta de **verde pastel**: lo que se ve no es
  toda la carpeta. Si terminó de buscar y no hay ninguna coincidencia, se
  pinta de **rojo pastel**. Esc borra el filtro; al cambiar de carpeta se limpia solo.
- **Respondidos**: una flechita en la lista marca los mensajes que
  respondiste. **Clic en la flecha** abre tu respuesta en una ventana: se
  busca en Enviados (en IMAP lo busca el servidor, por *In-Reply-To* o
  *References*).
- **Importantes**: clic en la columna **!** de un mensaje (o Ctrl+I) para
  marcarlo; la fila se resalta con fondo naranja claro y un **!** rojo. En
  IMAP es la marca estándar `\Flagged` (la ven también otros programas); en
  Maildir, la letra `F` del nombre del archivo.
- **Varios mensajes a la vez**: Shift y Ctrl para seleccionar.
  - **Mover o copiar**: arrastrar a una carpeta del árbol abre un menú
    con *Mover aquí* y *Copiar aquí* (con Ctrl apretado al soltar copia
    directo; con Mayús, mueve). Al arrastrar cerca del borde de arriba o
    de abajo del árbol, se desplaza solo (más rápido cuanto más cerca), y
    quedarse un momento sobre una carpeta cerrada la abre. También clic derecho → *Mover a ▸* o
    *Copiar a ▸*. Funciona dentro de una cuenta IMAP (lo hace el servidor),
    **entre cuentas distintas**, entre carpetas locales, de local al
    servidor (sirve para subir el correo viejo de Sylpheed) y del servidor
    a una carpeta local. Los mensajes que todavía no se bajaron se bajan
    completos para pasarlos; al mover, el original se borra recién cuando
    el destino confirmó que lo guardó.
  - Si el servidor **se niega a mover o borrar** (por ejemplo, con la
    casilla llena), los mensajes vuelven a verse enseguida y aparece un
    aviso con la respuesta del servidor y, si la informa (`QUOTA`), cuánto
    de la cuota está usado.
  - **Borrar** (Supr): a la Papelera de la cuenta; en la Papelera, o si la
    cuenta no tiene, pregunta antes de borrar para siempre. En carpetas
    locales usa `trash` (la de Sylpheed) si existe.
  - Marcar como leído o no leído (Ctrl+U).
- **Carpetas del servidor**: clic derecho en una carpeta IMAP → *Carpeta
  nueva…*, *Renombrar…* y *Borrar carpeta…* (con sus subcarpetas, pide
  confirmación); en la Papelera y en Spam, *Vaciar…*. En la cuenta,
  *Actualizar la lista de carpetas* trae las creadas desde otro programa
  o el webmail. En la cuenta, *Carpeta
  nueva…* crea una de primer nivel (o dentro de la Entrada, en servidores
  donde todo cuelga de ella). También *Archivo → Nueva carpeta…*. Los
  nombres con tildes o «&» se guardan en el formato de IMAP (UTF-7
  modificado). Las carpetas «Entrada/Sent», «Entrada/Trash», etc. (que
  crean algunos programas dentro de la Entrada) se pueden *Sacar de la
  Entrada* o, si ya hay una igual de primer nivel, *Unir con «Sent»*:
  pasa los mensajes y borra la de adentro. La que PelicanMail usa para
  Enviados, Borradores y Papelera lleva su ícono, esté donde esté, y si
  la cuenta no tiene, se crea de primer nivel. Al renombrar, la caché local se renombra también para no
  bajar todo de nuevo. La Entrada, Enviados, Borradores y la Papelera no se
  pueden renombrar ni borrar. Si el servidor se niega, aparece un aviso con
  su respuesta.
- **Escribir, responder y reenviar** (Ctrl+N, Ctrl+R, Ctrl+Shift+R, Ctrl+L,
  o los botones de la barra; también en la ventana de un mensaje abierto
  con doble clic):
  - De (elegís la cuenta), Para, Cc, Cco (botón *Cco*), Asunto. Al escribir
    una dirección se completa con todo lo conocido: grupos (ícono de dos
    personas: al elegirlo se cargan todos sus integrantes), contactos de la
    libreta y cualquier dirección que hayas visto o usado, aunque no esté
    en la libreta. El botón *Libreta* elige destinatarios para Para, Cc o
    Cco.
  - Firma por defecto: «Enviado con PelicanMail» (se cambia o se borra en
    *Editar → Cuentas → Firma*).
  - **De:** elige la cuenta con la que sale el mensaje (solo las
    habilitadas). Al responder o reenviar se elige sola la cuenta a la que
    te escribieron (mira *Delivered-To*, Para y Cc), aunque el mensaje esté
    en una carpeta de otra cuenta; si no es de ninguna, la de la carpeta.
  - Responder cita el original con «El …, … escribió:» y pone la firma de
    la cuenta; responder a todos agrega a los demás destinatarios sin
    repetirte. Si el original venía cifrado, la respuesta sale cifrada.
  - Reenviar incluye los adjuntos del original.
  - **Adjuntos**: botón *Adjuntar* o **arrastrando archivos** a la ventana;
    aparecen en una barra lateral a la derecha, como en la lectura.
  - **Firmar** y **cifrar** con GnuPG (PGP/MIME). Al cifrar también va una
    copia para vos, así podés leer lo que está en Enviados.
  - **Corrector ortográfico** (gtkspell): botón *Ortografía* para activarlo
    o desactivarlo y botón de **idioma** con los diccionarios instalados
    (por ejemplo «Español (Uruguay)»). Clic derecho sobre una palabra
    subrayada para ver sugerencias. Se recuerda la elección.
  - **Deshacer** (Ctrl+Z) y **rehacer** (Ctrl+Mayús+Z o Ctrl+Y), en el
    texto y en Para, Cc, Cco y Asunto; también con clic derecho. Lo escrito
    se deshace de a palabras, y un borrado grande (por ejemplo seleccionar
    todo y borrar) vuelve entero con un solo Ctrl+Z.
  - **Borradores** (Ctrl+S): se guardan en la carpeta Borradores del
    servidor; cada vez que guardás se reemplaza el anterior. En Borradores,
    doble clic sigue escribiendo el borrador. Al cerrar con cambios
    pregunta si guardarlo.
  - **Envío por SMTP** (SSL/TLS o STARTTLS, AUTH PLAIN/LOGIN) en un hilo
    aparte; la copia queda en Enviados y el original se marca como
    respondido. Si el puerto y la seguridad no coinciden (SSL/TLS en 587,
    STARTTLS en 465) se corrige solo, nunca sin cifrar.
- **Libreta de direcciones** (botón *Libreta*, *Editar → Libreta de
  direcciones* o Ctrl+Mayús+B):
  - Se va llenando sola con las direcciones de los mensajes recibidos y
    enviados (pestaña *Todas las conocidas*), que sirven para completar al
    escribir.
  - Al lado de cada dirección de un mensaje (De, Para, Cc) hay un botoncito
    con una persona y un **+**: abre «Agregar a la libreta» con la dirección
    y el nombre ya cargados y el cursor en el nombre; Enter confirma. Si ya
    está en la libreta se ve la persona sola (clic para editarla).
  - En *Todas las conocidas*, el **+** de cada fila la pasa a la libreta
    (si le falta el nombre, lo pide). Para varias: elegirlas con Ctrl o
    Mayús y usar *Agregar a la libreta*.
  - Contactos y **grupos** se crean, editan y borran desde la ventana de la
    libreta, que también busca por nombre o dirección y tiene *Redactar*
    para escribirles a los seleccionados.
  - **Clic derecho** sobre un contacto, grupo o dirección conocida (también
    después de buscar): *Escribir un mensaje*, *Copiar la dirección* (solo
    el correo; de un grupo, el de todos), *Copiar con el nombre*
    («Nombre <correo>»), y *Editar*/*Eliminar* o *Agregar a la libreta*.
    Abierta desde la ventana de redacción, también *Agregar a Para/Cc/Cco*.
  - Se guarda en `~/.local/share/pelicanmail/libreta` (contactos y grupos)
    y `~/.local/share/pelicanmail/direcciones` (conocidas).
- **Con conexión / sin conexión**: el cable de la barra de estado (abajo a
  la derecha). Clic para trabajar sin conexión: no se conecta a ningún
  servidor y se puede leer lo ya descargado.
- **Barra lateral de adjuntos** a la derecha del cuerpo del mensaje (debajo
  en el diseño de 3 columnas):
  ícono, nombre y debajo tamaño · tipo. Aparece solo si hay adjuntos y se
  ensancha arrastrando el divisor:
  - **Doble clic** o Enter: abre con el programa que el sistema tiene para
    ese tipo (visor de imágenes, lector de PDF, LibreOffice…), aunque el
    adjunto venga marcado como genérico (se reconoce por la extensión).
    Si no hay ninguna, aparece un diálogo para elegirla entre las instaladas;
    con "Usar siempre" queda guardada (en `~/.config/mimeapps.list`), sin
    escribir comandos.
  - **Clic derecho**: *Abrir*, *Abrir con ▸*, *Guardar como…*.
  - Botón **Guardar todo…** y botones chicos para abrir y guardar como.
  - **Arrastrar** un adjunto al escritorio o a una carpeta lo copia ahí.
  - **Miniaturas** de las imágenes adjuntas (*Ver → Miniaturas*).
  - Pide confirmación antes de abrir adjuntos ejecutables.
- **IMAP** (TLS o STARTTLS): las carpetas del servidor aparecen debajo de
  la cuenta, con la cantidad de no leídos; los no leídos van en negrita y
  al abrir un mensaje se marca como leído también en el servidor. Cada
  cuenta trabaja en su propio hilo, así la ventana nunca se traba, y revisa
  el correo nuevo cada 5 minutos.
  - **Caché local en Maildir**, en `~/.local/share/pelicanmail/<cuenta>/`:
    encabezados de todo y mensajes completos de los últimos 30 días; los
    más viejos se bajan al abrirlos. Sin conexión se ve la copia local.
    Al sincronizar una carpeta grande, la barra de abajo muestra la etapa
    y el avance («Enviados: encabezados 234/1948 (12 %)»), la lista se
    va llenando mientras tanto, y un mensaje que se abre se baja enseguida
    (el hilo lo atiende entre tanda y tanda) en lugar de esperar a que
    termine todo.
    Las copias de lo enviado y los borradores se guardan en el servidor;
    si la cuenta no tiene Enviados o Borradores, se crean («Sent»,
    «Drafts»). Las copias que versiones anteriores dejaron en la PC por
    eso (`~/.local/share/pelicanmail/local/`) se suben solas a la cuenta
    del remitente al conectar.
    De los que solo tienen encabezados, el servidor informa el tamaño real
    y la estructura (`RFC822.SIZE` y `BODYSTRUCTURE`), así la lista muestra
    el tamaño y el clip de adjuntos sin bajar el mensaje.
  - **Certificados**: se verifican con las autoridades del sistema. Si uno
    no es confiable (por ejemplo, autofirmado) se muestra su huella SHA-256
    y se puede confiar en ese certificado puntual.
  - Si la contraseña falta o el servidor la rechaza, se pide de nuevo.
- **Cuentas**: asistente paso a paso (la primera vez se ofrece solo) que
  reconoce Gmail, Outlook, Yahoo, iCloud, GMX, Posteo, Riseup, Disroot y
  Proton (Bridge) y completa servidores y puertos. Para otros dominios
  **detecta los servidores**: consulta el DNS del dominio (registros SRV,
  RFC 6186/8314) y prueba `imap.`, `mail.`, `pop.`, `smtp.` y el dominio en
  los puertos habituales; lo encontrado aparece en una lista desplegable y
  siempre se puede escribir uno personalizado. Botón **Probar conexión**,
  que negocia TLS de verdad. Diálogo *Editar → Cuentas* para agregar,
  editar (General, Recepción, Envío, Firma), eliminar, elegir la
  predeterminada y **habilitar o deshabilitar** cada cuenta (una
  deshabilitada no se conecta). Avisa si una cuenta se conecta sin cifrar.
- **Contraseñas**: en `~/.config/pelicanmail/passwords`, aparte de la
  configuración (`accounts.conf`) y con permisos 0600. Se puede elegir no
  recordarlas. En la etapa 2 se podrán cifrar con tu clave GnuPG.
- **OpenPGP con GnuPG**: descifra y verifica PGP/MIME (cifrado, firmado y
  firmado dentro de cifrado) y PGP inline. La frase de tu clave la pide
  gpg-agent con su pinentry, como en cualquier programa de GnuPG. Una barra
  arriba del mensaje muestra el resultado:
  - **verde**: firma válida de una clave verificada;
  - **amarillo**: firma correcta pero la clave no está verificada, o falta
    la clave pública para comprobarla;
  - **rojo**: firma inválida (el mensaje se alteró), clave revocada, o no
    se pudo descifrar (con el motivo: falta tu clave privada, frase
    incorrecta, datos dañados…);
  - **azul**: cifrado sin firma.
  Al pasar el mouse por la barra se ve la huella, la fecha de la firma y la
  confianza en la clave. Los adjuntos de un mensaje cifrado aparecen ya
  descifrados en la barra lateral.

## Instalación rápida

Como usuario común (el instalador pide la contraseña de root solo cuando
hace falta; no hay que correrlo con `sudo`).

**Debian / Ubuntu**

```sh
sudo apt install git
git clone https://github.com/asterismo/pelicanmail.git
cd pelicanmail
./install.sh --deps
```

**Slackware 15.0** (ya trae `git` y todas las dependencias)

```sh
git clone https://github.com/asterismo/pelicanmail.git
cd pelicanmail
./install.sh              # o ./install.sh --package para tenerlo como paquete
```

Queda en el menú, en *Internet*, o se abre con `pelicanmail`.

**Actualizar**

```sh
cd pelicanmail
git pull
./install.sh
```

**Desinstalar**: `./uninstall.sh` (o `./uninstall.sh --purge` para borrar
también la configuración y los mensajes guardados; pregunta antes).

## Dependencias

**Slackware 15.0** (32 o 64 bits)

| Paquete | Serie | Para qué |
|---|---|---|
| `gtk+2`, `glib2`, `gmime` | l | interfaz y mensajes MIME |
| `glib-networking` | l | TLS para IMAP |
| `fontconfig` | x | cargar la fuente de emojis incluida |
| `gpgme`, `gnupg2`, `pinentry` | n | OpenPGP (GMime tiene que estar compilado con GPGME, como el de Slackware) |
| `gtkspell`, `enchant`, `hunspell` | l | corrector ortográfico (opcional: sin `gtkspell` compila igual, sin corrector) |
| diccionarios hunspell | SlackBuilds.org | por ejemplo `hunspell-es`, `hunspell-en` |
| `gcc`, `make`, `pkg-config` | d | compilar |
| `gettext-tools` | d | traducciones (opcional) |

Todo viene en la instalación completa de Slackware 15.0 (GMime 3.2.7).

**Debian / Ubuntu** (`./install.sh --deps` las instala solo; a mano:)

```sh
sudo apt install build-essential pkg-config gettext libgtk2.0-dev libgmime-3.0-dev \
    libglib2.0-dev libfontconfig-dev glib-networking ca-certificates gnupg \
    pinentry-gtk2 tar
# opcional, corrector ortográfico:
sudo apt install libgtkspell-dev hunspell-es
```

`glib-networking` y `ca-certificates` son imprescindibles aunque compile
sin ellos: sin eso no hay TLS y no conecta a ningún servidor. `gnupg` y
`pinentry-gtk2` se usan para OpenPGP y para el respaldo cifrado. Probado
en Ubuntu 24.04; los mismos nombres existen en Debian 12 y 13.

## Instalar

La forma fácil, desde la carpeta del código:

```sh
./install.sh                  # compila e instala en /usr/local
./install.sh --deps           # además instala lo que falte (ver abajo)
./install.sh --prefix /usr    # en otro lugar
```

`install.sh` detecta el sistema y revisa las dependencias, también las que
se usan al andar (como `glib-networking`). Si falta algo, dice qué
instalar; con `--deps` lo instala solo: con `apt` en Debian/Ubuntu (los
opcionales de a uno, y si alguno no existe en esa versión sigue sin él);
en Slackware no hace falta, ya viene todo en la instalación completa.

**Se corre sin `sudo`**, como usuario común: pide la contraseña de root
(con `sudo` o `su`) solo para instalar paquetes y para copiar a `/usr/local`.
Si igual se corre con `sudo ./install.sh`, compila como tu usuario (así
la carpeta del código no queda con archivos de root) e instala como root.

Queda en el menú, en *Internet* (y como programa para abrir archivos `.eml`), con su ícono en todos
los tamaños.

**A mano, con make**

```sh
make
sudo make install             # PREFIX=/usr/local por defecto
```

**Paquete de Slackware (SlackBuild)**

```sh
./install.sh --package
```

Eso usa `slackbuild/build-all.sh`: arma el `.tgz` de
PelicanMail con `slackbuild/pelicanmail.SlackBuild` y lo instala con `upgradepkg`.
Los paquetes quedan en `/tmp`. El SlackBuild detecta solo si la máquina es
i586/i686 (32 bits) o x86_64, y también sirve suelto, al estilo
SlackBuilds.org, con `pelicanmail-0.3.0.tar.gz` en `slackbuild/`.

## Desinstalar

```sh
./uninstall.sh                # quita lo que instaló install.sh o el paquete
./uninstall.sh --purge        # además borra tu configuración (pregunta antes)
```

Si se instaló como paquete de Slackware, `uninstall.sh` usa `removepkg`
(también se puede correr `removepkg pelicanmail` directamente). Si se instaló a
mano: `sudo make uninstall`, con el mismo `PREFIX`.

`--purge` borra `~/.config/pelicanmail`, `~/.local/share/pelicanmail` y
`~/.cache/pelicanmail`: las cuentas y el correo descargado. Lo que está
en el servidor IMAP no se toca, ni tus claves de GnuPG.

## Idiomas

| Idioma | Código |
|---|---|
| Español | `es` |
| English (idioma base del código) | `en` |
| Português (Brasil) | `pt` |
| Français | `fr` |
| Italiano | `it` |
| Deutsch | `de` |

PelicanMail usa el idioma del sistema (`LANG`). Para probar otro sin cambiar
nada:

```sh
LANGUAGE=fr pelicanmail
```

Si el idioma del sistema no está en la lista, aparece en inglés. Las
traducciones están en `po/` y se compilan con `msgfmt` (paquete
`gettext-tools` en Slackware, `gettext` en Debian/Ubuntu); sin él, el
programa se compila igual, pero solo en inglés. Las correcciones son
bienvenidas: se editan en `po/LANG.po` y se prueban con `make` y
`./pelicanmail`, que encuentra solo las traducciones de la carpeta `locale/`.

Para agregar un idioma:

```sh
msginit -i po/pelicanmail.pot -o po/nl.po -l nl_NL.UTF-8   # crear y traducir
echo nl >> po/LINGUAS
make
```

Después de cambiar textos en el código, `make pot` actualiza la plantilla
y los `.po`.

## Uso

```
pelicanmail                 # abre ~/Mail si existe
pelicanmail ~/Mail          # una carpeta (Maildir o .eml)
pelicanmail msg1.eml ...    # mensajes sueltos
```

## Correos de prueba

```sh
make
make samples                       # crea correos de prueba en tests/samples/
make crypto-samples KEY=tu@correo  # firmados y cifrados con TU clave GnuPG
./pelicanmail tests/samples
```

## Emojis

GTK2 dibuja los emojis con Pango, así que hace falta una fuente que los
tenga. Si no hay ninguna instalada, PelicanMail usa la fuente **Noto
Emoji** (monocroma, licencia OFL, en `data/fonts/`), que viene con el
programa y se carga solo para él: no hace falta instalar nada. Si tenés
*Noto Color Emoji* u otra fuente de emojis, se usa esa.

## Plan

1. ~~Lector local: Maildir/.eml, asuntos con emojis, adjuntos, orden~~ ✔
2. ~~OpenPGP con GPGME (vía GMime): descifrar PGP/MIME e inline, verificar
   firmas, indicador verde/amarillo/rojo~~ ✔
3. ~~IMAP: TLS/STARTTLS, carpetas, caché Maildir, leído/no leído~~ ✔
4. ~~Redactar y enviar (SMTP), firmar y cifrar, borradores, corrector;
   importantes, mover y borrar; sin conexión~~ ✔
5. ~~Respaldo completo en `.tar.gz` (cuentas, configuración y mensajes) y
   restaurarlo~~ ✔; panel de cuentas
6. ~~Carpetas grandes (40–50 mil mensajes): índice por carpeta y menos
   memoria~~ ✔
7. IDLE (correo instantáneo), POP3

La red irá siempre en hilos aparte para no bloquear la interfaz.

## Estructura

```
data/           logo (SVG y PNG de 16 a 256 px, dibujado en
                data/icons/make_icons.py), lanzador .desktop y
                data/fonts/: Noto Emoji (OFL) para los emojis
po/             traducciones (plantilla .pot y un .po por idioma)
slackbuild/     SlackBuild y build-all.sh para el paquete .tgz
install.sh      instalador; uninstall.sh lo deshace
src/main.c      arranque, argumentos
src/mainwin.c   ventana principal, árbol de carpetas, lista de mensajes
src/msgview.c   vista del mensaje, barra de cifrado, barra de adjuntos
src/message.c   GMime: carga, cuerpo, adjuntos, detección PGP, HTML→texto
src/attach.c    guardar, extraer a temporal, abrir con la app asociada
src/account.c   cuentas: modelo, accounts.conf, passwords, autodetección
src/accountdlg.c asistente de nueva cuenta, editor y lista de cuentas
src/probe.c     detección de servidores (SRV + nombres típicos) y pruebas
src/crypto.c    OpenPGP: descifrar y verificar (GMime + GPGME)
src/imap.c      cliente IMAP sobre GIO (TLS, AUTH PLAIN/LOGIN, LIST, FETCH…)
src/mailsync.c  hilo por cuenta, sincronización y caché Maildir
src/smtp.c      cliente SMTP sobre GIO (SSL/TLS, STARTTLS, AUTH PLAIN/LOGIN)
src/addrbook.c  libreta: direcciones conocidas, contactos, grupos,
                autocompletar y ventana de la libreta
src/localstore.c guardar mensajes en carpetas locales (Maildir, MH, .eml)
src/summary.c   índice por carpeta (resúmenes de los mensajes, como la
                caché de Sylpheed)
src/msglist.c   modelo propio de la lista de mensajes sobre el índice
src/single.c    una sola ventana por sesión (socket Unix)
src/bodyview.c  cuerpo del mensaje: enlaces, citas y la vista HTML
src/prefs.c     preferencias de lectura (texto plano, fuente, HTML)
src/netlog.c    registro de conexiones en memoria (sin contraseñas)
src/logwin.c    ventana del registro de conexiones
src/backup.c    exportar e importar todo (tar + gpg simétrico)
src/compose.c   ventana de redacción: responder, reenviar, adjuntos,
                firmar y cifrar, borradores, corrector, direcciones
src/icons.c     íconos chicos en pixel art (clip, candado, sello, cable,
                contacto, agregar contacto, grupo)
tests/          generadores de correos de prueba (make samples,
                make crypto-samples)
```

Los adjuntos que se abren se copian como solo lectura en
`~/.cache/pelicanmail/adjuntos-*`. Esas copias se borran al iniciar la sesión
siguiente.

## Ícono

Hay dos dibujos, los dos en `data/icons/make_icons.py`, el mismo archivo en
los ocho programas de la familia, así todos siguen siendo del mismo juego
(estilo GNUstep / WindowMaker: luz arriba a la izquierda, sombra suave y
contorno fino):

- **El ícono** (`pelicanmail.svg` y PNG de 16 a 256 px): el sobre de frente,
  ocupando todo el ancho, con la solapa marcada, el lacre rojo y el borde de
  correo aéreo, en grande y llenando el cuadrado, con el pelícano chico abajo
  a la izquierda. De 16 a 24 px va sin el animalito y con el contorno más
  grueso. Es el de la ventana, la barra de tareas, el menú y el dock de
  WindowMaker: cada programa de la familia tiene su forma y su color, para
  reconocerlo de un vistazo.
- **El logo** (`pelicanmail-logo.svg` y PNG de 48 a 256 px): el animal grande, de
  perfil, con su objeto. Va en *Ayuda → Acerca de* y en este README.

<p align="center"><img src="data/icons/hicolor/48x48/apps/pelicanmail.png" alt="ícono a 48 px" width="48" height="48"> &nbsp; <img src="data/icons/hicolor/24x24/apps/pelicanmail.png" alt="ícono a 24 px" width="24" height="24"> &nbsp; <img src="data/icons/hicolor/16x16/apps/pelicanmail.png" alt="ícono a 16 px" width="16" height="16"> &nbsp; &nbsp; &nbsp; <img src="data/icons/hicolor/64x64/apps/pelicanmail-logo.png" alt="logo" width="64" height="64"></p>
<p align="center"><sub>El ícono a 48, 24 y 16 px (como en la barra de tareas) y el logo.</sub></p>

Para retocarlos se edita ese archivo y se corre `make icons`.
Necesita `rsvg-convert` (librsvg, serie l de Slackware; `librsvg2-bin` en
Debian/Ubuntu). `python3 data/icons/make_icons.py --hoja logos.png` dibuja
los ocho juntos, íconos y logos.

## Apoyá el proyecto

Este programa y los demás de la familia son software libre, hechos en
Uruguay en mis ratos libres. Si te sirven y querés ayudar a que la manada
siga creciendo, podés hacer una donación por PayPal:

<p align="center"><a href="https://www.paypal.com/donate/?hosted_button_id=79X56QG5C8SQ6"><img src="https://img.shields.io/badge/Donar_con-PayPal-00457C?style=for-the-badge" alt="Donar con PayPal"></a></p>

También ayuda mucho avisar de errores, proponer mejoras o sumar una
traducción. ¡Gracias!

## Licencia

Código: GNU GPL v3 o posterior (ver `COPYING`). Copyright © 2026 Santiago Roland Alvarez (@asterismo).
