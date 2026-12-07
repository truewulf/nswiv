CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

PROTO_DIR = protocol
PROTO_XDG = ${PROTO_DIR}/xdg-shell.xml
PROTO_VIEWPORTER = ${PROTO_DIR}/viewporter.xml
PROTO_FRAC = ${PROTO_DIR}/fractional-scale-v1.xml

PROTO_GEN = \
	${PROTO_DIR}/xdg-shell-client-protocol.h \
	${PROTO_DIR}/xdg-shell-protocol.c \
	${PROTO_DIR}/viewporter-client-protocol.h \
	${PROTO_DIR}/viewporter-protocol.c \
	${PROTO_DIR}/fractional-scale-v1-client-protocol.h \
	${PROTO_DIR}/fractional-scale-v1-protocol.c

PKGS = wayland-client pixman-1 xkbcommon wld freetype2 fontconfig
PKG_CFLAGS != $(PKG_CONFIG) --cflags ${PKGS}
PKG_LIBS != $(PKG_CONFIG) --libs ${PKGS}

CFLAGS ?= -O2 -g
CFLAGS += -std=c99 -Wall -Wextra -Wpedantic
CFLAGS += -I. -I./protocol
CFLAGS += ${PKG_CFLAGS}

LDFLAGS ?=
LDLIBS += ${PKG_LIBS}

SOURCES = \
	nswiv.c \
	conf.c \
	image.c \
	text.c \
	${PROTO_DIR}/xdg-shell-protocol.c \
	${PROTO_DIR}/viewporter-protocol.c \
	${PROTO_DIR}/fractional-scale-v1-protocol.c

OBJECTS = ${SOURCES:.c=.o}

.PHONY: all clean install
.SUFFIXES:
.SUFFIXES: .c .o
PREFIX ?= /usr/local
BINDIR ?= ${PREFIX}/bin

all: nswiv

${PROTO_DIR}/xdg-shell-client-protocol.h: ${PROTO_XDG}
	${WAYLAND_SCANNER} client-header ${PROTO_XDG} $@
${PROTO_DIR}/xdg-shell-protocol.c: ${PROTO_XDG}
	${WAYLAND_SCANNER} public-code ${PROTO_XDG} $@
${PROTO_DIR}/viewporter-client-protocol.h: ${PROTO_VIEWPORTER}
	${WAYLAND_SCANNER} client-header ${PROTO_VIEWPORTER} $@
${PROTO_DIR}/viewporter-protocol.c: ${PROTO_VIEWPORTER}
	${WAYLAND_SCANNER} public-code ${PROTO_VIEWPORTER} $@
${PROTO_DIR}/fractional-scale-v1-client-protocol.h: ${PROTO_FRAC}
	${WAYLAND_SCANNER} client-header ${PROTO_FRAC} $@
${PROTO_DIR}/fractional-scale-v1-protocol.c: ${PROTO_FRAC}
	${WAYLAND_SCANNER} public-code ${PROTO_FRAC} $@

nswiv.o: vendor/conf.h vendor/text.h ${PROTO_DIR}/xdg-shell-client-protocol.h \
	${PROTO_DIR}/viewporter-client-protocol.h \
	${PROTO_DIR}/fractional-scale-v1-client-protocol.h

conf.o: config.h vendor/conf.h

.c.o:
	${CC} ${CFLAGS} ${CPPFLAGS} -c -o $@ $<

nswiv: $(OBJECTS)
	${CC} ${LDFLAGS} -o $@ ${OBJECTS} ${LDLIBS}

clean:
	rm -f $(OBJECTS) nswiv ${PROTO_GEN}

install: nswiv
	install -d ${DESTDIR}${BINDIR}
	install -m 755 nswiv ${DESTDIR}${BINDIR}/nswiv
	install -m 755 extra/imgv ${DESTDIR}${BINDIR}/nswiv-unsupported
