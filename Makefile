CC      ?= gcc
CXX     ?=
AR      ?= ar
CFLAGS  ?= -O2 -g0
WARN    := -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare
DEFS    := -DRB_VERSION=\"1.0.0\"
INC     := -Isrc -Ithird_party -Ithird_party/quickjs -Ithird_party/mbedtls-3.6.2/include
LDFLAGS ?=
LIBS    := -lm -lpthread

TP      := third_party
QJS_SRC := $(TP)/quickjs/quickjs.c $(TP)/quickjs/libregexp.c $(TP)/quickjs/xsum.c \
           $(TP)/quickjs/libunicode.c $(TP)/quickjs/cutils.c
QJS_OBJ := $(patsubst $(TP)/quickjs/%.c,build/qjs/%.o,$(QJS_SRC))
APP_SRC := $(wildcard src/*.c)
APP_OBJ := $(patsubst src/%.c,build/%.o,$(APP_SRC))

MBED    := $(TP)/mbedtls-3.6.2
MBED_LIBS := $(MBED)/library/libmbedtls.a $(MBED)/library/libmbedx509.a $(MBED)/library/libmbedcrypto.a

.PHONY: all clean mbed qjs zip

all: build/rbrowse

build/qjs/%.o: $(TP)/quickjs/%.c
	@mkdir -p build/qjs
	$(CC) $(CFLAGS) $(WARN) $(DEFS) -I$(TP)/quickjs -c $< -o $@

build/%.o: src/%.c src/rb.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) $(DEFS) $(INC) -c $< -o $@

mbed:
	$(MAKE) -C $(MBED) lib

$(MBED_LIBS):
	$(MAKE) -C $(MBED) lib

build/rbrowse: $(APP_OBJ) $(QJS_OBJ) $(MBED_LIBS)
	$(CC) $(LDFLAGS) -o $@ $(APP_OBJ) build/qjs/quickjs.o build/qjs/libregexp.o build/qjs/libunicode.o build/qjs/cutils.o build/qjs/xsum.o $(MBED_LIBS) $(LIBS)

clean:
	rm -rf build

zip: build/rbrowse
	./tools/pack_zip.sh
