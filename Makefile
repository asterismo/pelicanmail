# PelicanMail - cliente de correo liviano (GTK2 + GMime)
# Licencia: GPLv3 o posterior
# Compila igual en Slackware 15.0 de 32 (i586/i686) y 64 bits, y en
# Debian/Ubuntu. Ver README.md, o usar ./install.sh, que hace todo.

APP      = pelicanmail
VERSION  = 0.3.0

PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
LOCALEDIR ?= $(DATADIR)/locale
DESTDIR ?=

CC      ?= gcc
PKGS     = gtk+-2.0 gmime-3.0 gio-2.0 gio-unix-2.0 fontconfig
# corrector ortográfico: opcional (gtkspell 2, serie l de Slackware)
SPELL   := $(shell pkg-config --exists gtkspell-2.0 && echo gtkspell-2.0)
ifneq ($(SPELL),)
PKGS    += $(SPELL)
SPELL_FLAGS = -DHAVE_GTKSPELL
endif
CFLAGS  ?= -O2 -g
# flags propias aparte, para que CFLAGS="..." desde un SlackBuild no las pise
ALL_CFLAGS = $(CFLAGS) -std=gnu99 -Wall -Wextra -Wno-unused-parameter \
           -Wno-deprecated-declarations \
           -DDATADIR=\"$(DATADIR)\" -DLOCALEDIR=\"$(LOCALEDIR)\" $(SPELL_FLAGS) \
           $(shell pkg-config --cflags $(PKGS))
ALL_LIBS = $(shell pkg-config --libs $(PKGS)) $(LDLIBS)

SRC = src/main.c src/tbstyle.c src/crypto.c src/mainwin.c src/msgview.c src/message.c src/attach.c \
      src/account.c src/accountdlg.c src/probe.c \
      src/imap.c src/mailsync.c src/icons.c src/smtp.c src/compose.c src/addrbook.c src/localstore.c \
      src/summary.c src/msglist.c src/single.c \
      src/prefs.c src/bodyview.c src/netlog.c src/logwin.c src/backup.c src/undo.c
OBJ = $(SRC:.c=.o)

ICON_SIZES = 16 22 24 32 48 64 128 256
LOGO_SIZES = 48 64 128 256
LINGUAS   := $(shell cat po/LINGUAS 2>/dev/null)
MO         = $(foreach l,$(LINGUAS),locale/$(l)/LC_MESSAGES/$(APP).mo)
MSGFMT    := $(shell command -v msgfmt 2>/dev/null)

# Si falta alguna dependencia, avisar claro antes de compilar
ifeq ($(filter clean dist icons uninstall pot,$(MAKECMDGOALS)),)
MISSING := $(shell for p in $(PKGS); do pkg-config --exists $$p || printf '%s ' $$p; done)
ifneq ($(strip $(MISSING)),)
$(error Falta: $(MISSING)-- Slackware 15.0: viene en la serie l (gtk+2, gmime, glib2). Debian/Ubuntu: ./install.sh --deps (o sudo apt install build-essential pkg-config gettext libgtk2.0-dev libgmime-3.0-dev libglib2.0-dev libfontconfig-dev glib-networking ca-certificates gnupg pinentry-gtk2))
endif
endif

all: $(APP) translations

$(APP): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(ALL_LIBS)

src/%.o: src/%.c src/*.h
	$(CC) $(ALL_CFLAGS) -c -o $@ $<

# Traducciones: po/*.po -> locale/LANG/LC_MESSAGES/pelicanmail.mo
# (sin msgfmt se compila igual, solo que en inglés)
ifneq ($(MSGFMT),)
translations: $(MO)
else
translations:
	@echo "Aviso: no está msgfmt (paquete gettext-tools en Slackware, gettext en Debian):"
	@echo "       PelicanMail queda solo en inglés."
endif

locale/%/LC_MESSAGES/$(APP).mo: po/%.po
	@mkdir -p $(dir $@)
	$(MSGFMT) --check -o $@ $<

# Rehace la plantilla y actualiza los .po después de cambiar textos
pot:
	xgettext --from-code=UTF-8 --keyword=_ --keyword=N_ --add-comments=TRANSLATORS \
		--package-name=$(APP) --package-version=$(VERSION) \
		--msgid-bugs-address=https://github.com/asterismo/$(APP)/issues \
		-o po/$(APP).pot $(SRC)
	for l in $(LINGUAS); do msgmerge -q -U --backup=none po/$$l.po po/$(APP).pot; done

# Correos de prueba: make samples && ./pelicanmail tests/samples
tests/make-samples: tests/make-samples.c
	$(CC) $(ALL_CFLAGS) -o $@ $< $(shell pkg-config --libs glib-2.0)

samples: tests/make-samples
	tests/make-samples tests/samples

# Correos firmados y cifrados con tu clave: make crypto-samples KEY=tu@correo
tests/make-crypto-samples: tests/make-crypto-samples.c
	$(CC) $(ALL_CFLAGS) -o $@ $< $(shell pkg-config --libs gmime-3.0)

crypto-samples: tests/make-crypto-samples
	@test -n "$(KEY)" || { echo "Usá: make crypto-samples KEY=tu@correo"; exit 1; }
	tests/make-crypto-samples tests/samples "$(KEY)"

# Regenera el logo (estilo GNUstep, igual en toda la familia) desde
# data/icons/make_icons.py; necesita rsvg-convert
icons:
	python3 data/icons/make_icons.py

install: all
	install -Dm755 $(APP) $(DESTDIR)$(BINDIR)/$(APP)
	install -Dm644 data/$(APP).desktop $(DESTDIR)$(DATADIR)/applications/$(APP).desktop
	install -Dm644 data/fonts/NotoEmoji-Regular.ttf $(DESTDIR)$(DATADIR)/$(APP)/fonts/NotoEmoji-Regular.ttf
	install -Dm644 data/fonts/OFL.txt $(DESTDIR)$(DATADIR)/$(APP)/fonts/OFL.txt
	for s in $(ICON_SIZES); do \
		install -Dm644 data/icons/hicolor/$${s}x$${s}/apps/$(APP).png \
			$(DESTDIR)$(DATADIR)/icons/hicolor/$${s}x$${s}/apps/$(APP).png; \
	done
	install -Dm644 data/icons/hicolor/scalable/apps/$(APP).svg \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP).svg
	for s in $(LOGO_SIZES); do \
		install -Dm644 data/icons/hicolor/$${s}x$${s}/apps/$(APP)-logo.png \
			$(DESTDIR)$(DATADIR)/icons/hicolor/$${s}x$${s}/apps/$(APP)-logo.png; \
	done
	install -Dm644 data/icons/hicolor/scalable/apps/$(APP)-logo.svg \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP)-logo.svg
	for m in $(wildcard locale/*/LC_MESSAGES/$(APP).mo); do \
		l=$${m#locale/}; l=$${l%%/*}; \
		install -Dm644 $$m $(DESTDIR)$(LOCALEDIR)/$$l/LC_MESSAGES/$(APP).mo; \
	done
	if [ -z "$(DESTDIR)" ]; then \
		gtk-update-icon-cache -q -t $(DATADIR)/icons/hicolor 2>/dev/null || true; \
		update-desktop-database -q $(DATADIR)/applications 2>/dev/null || true; \
	fi

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(APP) \
		$(DESTDIR)$(DATADIR)/applications/$(APP).desktop \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP).svg \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$(APP)-logo.svg \
		$(DESTDIR)$(DATADIR)/$(APP)/fonts/NotoEmoji-Regular.ttf \
		$(DESTDIR)$(DATADIR)/$(APP)/fonts/OFL.txt
	-rmdir $(DESTDIR)$(DATADIR)/$(APP)/fonts $(DESTDIR)$(DATADIR)/$(APP) 2>/dev/null
	for s in $(ICON_SIZES); do \
		rm -f $(DESTDIR)$(DATADIR)/icons/hicolor/$${s}x$${s}/apps/$(APP).png \
			$(DESTDIR)$(DATADIR)/icons/hicolor/$${s}x$${s}/apps/$(APP)-logo.png; \
	done
	for l in $(LINGUAS); do rm -f $(DESTDIR)$(LOCALEDIR)/$$l/LC_MESSAGES/$(APP).mo; done
	if [ -z "$(DESTDIR)" ]; then \
		gtk-update-icon-cache -q -t $(DATADIR)/icons/hicolor 2>/dev/null || true; \
		update-desktop-database -q $(DATADIR)/applications 2>/dev/null || true; \
	fi

clean:
	rm -f $(OBJ) $(APP) tests/make-samples tests/make-crypto-samples
	rm -rf locale

dist: clean
	rm -rf /tmp/$(APP)-$(VERSION)
	mkdir -p /tmp/$(APP)-$(VERSION)
	cp -r Makefile README.md COPYING install.sh uninstall.sh src data po tests slackbuild \
		/tmp/$(APP)-$(VERSION)/
	tar -C /tmp -czf $(APP)-$(VERSION).tar.gz $(APP)-$(VERSION)
	rm -rf /tmp/$(APP)-$(VERSION)

.PHONY: all translations pot install uninstall clean dist samples crypto-samples icons
