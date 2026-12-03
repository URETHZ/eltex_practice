CC      = gcc
CFLAGS  ?= -std=c11 -Wall -Wextra -Wpedantic -O2
CPPFLAGS += -D_GNU_SOURCE

.PHONY: all clean setcap

all: server client

server: server.o common.o client_table.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

client: client.o common.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

server.o: server.c common.h client_table.h
client.o: client.c common.h
common.o: common.c common.h
client_table.o: client_table.c client_table.h

# Позволяет запускать программы без sudo (сама цель требует sudo)
setcap: all
	sudo setcap cap_net_raw+ep server
	sudo setcap cap_net_raw+ep client

clean:
	rm -f server client *.o
