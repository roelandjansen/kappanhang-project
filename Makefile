CC      = gcc
CFLAGS  = -Wall -Wextra -Wformat=2 -Wmissing-prototypes -Wunused-variable \
          -std=c11 -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2
LDFLAGS = -pthread -lm -lpulse-simple -lpulse

SOURCES = main.c log.c args.c stream_common.c control_stream.c pkt0.c pkt7.c \
          seqbuf.c audio_stream.c serial_stream.c serial_port.c \
          serial_tcp_server.c status_log.c hotkeys.c keyboard.c cmdrunner.c \
          netstat.c utils.c rigctld.c civ_control.c

OBJECTS = $(SOURCES:.c=.o)
DEPS    = $(SOURCES:.c=.d)
TARGET  = kappanhang

PREFIX      = /usr/local
INSTALL_DIR = $(PREFIX)/bin

TARBALL = kappanhang-project.tar.gz
.PHONY: all clean install uninstall dist

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(OBJECTS) -o $(TARGET) $(LDFLAGS)

# Compile and generate dependency files in one pass
%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# Pull in auto-generated header dependencies
-include $(DEPS)

install: all
	sudo install -m 755 $(TARGET) $(INSTALL_DIR)/$(TARGET)
	@echo "Installed $(TARGET) to $(INSTALL_DIR)/$(TARGET)"

uninstall:
	sudo rm -f $(INSTALL_DIR)/$(TARGET)
	@echo "Removed $(INSTALL_DIR)/$(TARGET)"

dist:
	tar zcvf $(TARBALL) *.c *.h LICENSE Makefile doc/*
clean:
	rm -f $(OBJECTS) $(DEPS) $(TARGET) $(TARBALL)
