CC      = gcc
CFLAGS  ?= -std=c11 -Wall -Wextra -Wpedantic -O2
CPPFLAGS += -D_GNU_SOURCE

.PHONY: all clean

all: taxi

taxi: taxi.o driver.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

taxi.o: taxi.c driver.h protocol.h
driver.o: driver.c driver.h protocol.h

clean:
	rm -f taxi *.o
