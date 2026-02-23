CC = gcc
CFLAGS = -Wall -Wextra -Wformat=2 -Wmissing-prototypes \
         -std=c11 -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2
LDFLAGS = -pthread -lm -lpulse-simple -lpulse
SOURCES = main.c log.c args.c stream_common.c control_stream.c pkt0.c pkt7.c \
          seqbuf.c audio_stream.c audio.c serial_stream.c serial_port.c \
          serial_tcp_server.c status_log.c hotkeys.c keyboard.c cmdrunner.c \
          netstat.c utils.c rigctld.c civ_control.c
OBJECTS = $(SOURCES:.c=.o)
TARGET = kappanhang

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(OBJECTS) -o $(TARGET) $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJECTS) $(TARGET)
