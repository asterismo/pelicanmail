# PelicanMail - cliente de correo GTK2
# Licencia: GPLv3 o posterior

PREFIX  ?= /usr/local
CC      ?= gcc
PKGS     = gtk+-2.0 gmime-3.0 gio-2.0
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu99 -Wall -Wextra -Wno-unused-parameter \
           -Wno-deprecated-declarations $(shell pkg-config --cflags $(PKGS))
LDLIBS  += $(shell pkg-config --libs $(PKGS))

SRC = src/main.c src/mainwin.c src/msgview.c src/message.c src/attach.c
OBJ = $(SRC:.c=.o)
BIN = pelicanmail

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.c src/*.h
	$(CC) $(CFLAGS) -c -o $@ $<

install: $(BIN)
	install -Dm755 $(BIN) $(DESTDIR)$(PREFIX)/bin/$(BIN)

clean:
	rm -f $(OBJ) $(BIN)

.PHONY: all install clean
