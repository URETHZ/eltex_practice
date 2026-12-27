obj-m := netlink_lab.o

KDIR ?= /lib/modules/$(shell uname -r)/build

.PHONY: all clean
all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean

.PHONY: client clean-client
client: user

user: user.c protocol.h
	$(CC) -std=c11 -Wall -Wextra -Wpedantic -O2 -o $@ user.c

clean-client:
	rm -f user
