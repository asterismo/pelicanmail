# PelicanMail - cliente de correo GTK2
# Licencia: GPLv3 o posterior

PREFIX  ?= /usr/local
CC      ?= gcc
PKGS     = gtk+-2.0 gmime-3.0 gio-2.0
CFLAGS  ?= -O2 -g
DATADIR ?= $(PREFIX)/share
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter \
           -Wno-deprecated-declarations $(shell pkg-config --cflags $(PKGS)) \
           -DDATADIR=\"$(DATADIR)\"
LDLIBS  += $(shell pkg-config --libs $(PKGS))

SRC = src/main.c src/crypto.c src/mainwin.c src/msgview.c src/message.c src/attach.c \
      src/account.c src/accountdlg.c src/probe.c \
      src/imap.c src/mailsync.c
OBJ = $(SRC:.c=.o)
BIN = pelicanmail

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.c src/*.h
	$(CC) $(CFLAGS) -c -o $@ $<

ICON_SIZES = 16 22 24 32 48 64 128 256

# Correos de prueba: make samples && ./pelicanmail tests/samples
tests/make-samples: tests/make-samples.c
	$(CC) $(CFLAGS) -o $@ $< $(shell pkg-config --libs glib-2.0)

samples: tests/make-samples
	tests/make-samples tests/samples

# Correos firmados y cifrados con tu clave: make crypto-samples KEY=tu@correo
tests/make-crypto-samples: tests/make-crypto-samples.c
	$(CC) $(CFLAGS) -o $@ $< $(shell pkg-config --libs gmime-3.0)

crypto-samples: tests/make-crypto-samples
	@test -n "$(KEY)" || { echo "Usá: make crypto-samples KEY=tu@correo"; exit 1; }
	tests/make-crypto-samples tests/samples "$(KEY)"

install: $(BIN)
	install -Dm755 $(BIN) $(DESTDIR)$(PREFIX)/bin/$(BIN)
	install -Dm644 data/pelicanmail.desktop \
		$(DESTDIR)$(DATADIR)/applications/pelicanmail.desktop
	for s in $(ICON_SIZES); do \
		install -Dm644 data/icons/hicolor/$${s}x$${s}/apps/pelicanmail.png \
			$(DESTDIR)$(DATADIR)/icons/hicolor/$${s}x$${s}/apps/pelicanmail.png; \
	done
	install -Dm644 data/icons/hicolor/scalable/apps/pelicanmail.svg \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/pelicanmail.svg
	if [ -z "$(DESTDIR)" ]; then gtk-update-icon-cache -q -t $(DATADIR)/icons/hicolor 2>/dev/null || true; fi

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(BIN) \
		$(DESTDIR)$(DATADIR)/applications/pelicanmail.desktop \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/pelicanmail.svg
	for s in $(ICON_SIZES); do \
		rm -f $(DESTDIR)$(DATADIR)/icons/hicolor/$${s}x$${s}/apps/pelicanmail.png; \
	done

clean:
	rm -f $(OBJ) $(BIN) tests/make-samples tests/make-crypto-samples

.PHONY: all install uninstall clean samples crypto-samples
