obj-m += sbpipe.o

KDIR := /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) CC=x86_64-linux-gnu-gcc modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean