ifneq ($(KERNELRELEASE),)
obj-m := sbpipe.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build
KCC ?= x86_64-linux-gnu-gcc
CFLAGS ?= -O2 -g
TESTFLAGS = -std=gnu11 -Wall -Wextra -Werror -pthread

.PHONY: all module tests mutant clean
all: module tests

module:
	$(MAKE) -C $(KDIR) M=$(CURDIR) CC=$(KCC) modules

tests: tests/functional tests/stress

tests/%: tests/%.c tests/check.h
	$(CC) $(CFLAGS) $(TESTFLAGS) $< -o $@ $(LDFLAGS)

# Never modify the real driver or overwrite the normal module.
mutant:
	mkdir -p tests/mutant
	cp sbpipe.c tests/mutant/
	patch --batch --forward --fuzz=0 -d tests/mutant < tests/sleep-locked.patch
	echo 'obj-m := sbpipe.o' > tests/mutant/Makefile
	$(MAKE) -C $(KDIR) M=$(CURDIR)/tests/mutant CC=$(KCC) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
	$(RM) tests/functional tests/stress
	$(RM) -r tests/mutant
endif
