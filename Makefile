# Makefile for the Scanner assignment.
#
# Naming convention:
#   U*  user-space programs and targets (no kernel involvement at all)
#   K*  kernel-side programs and targets (run these on the VM only)
#
# Kernel targets (on the VM):
#   make             build the module, ScannerMod.ko
#   make install     load it and create /dev/Scanner (uses sudo)
#   make try         run the professor's TryScanner on /dev/Scanner and
#                    compare its output with tr(1)
#   make ktest       run KTestDevice, the tests of /dev/Scanner
#   make uninstall   unload it and remove /dev/Scanner
#   make kclean      remove kernel build products
#
# User-space targets (anywhere):
#   make utest       build and run every user-space test
#                    (UTestScanner: engine; UTestDriver: driver model;
#                    then utry)
#   make utry        run UTryScanner (TryScanner.c on the driver model)
#                    and compare its output with tr(1)
#   make uvalgrind   run the user-space tests under valgrind (leak check)
#   make uclean      remove user-space build products

ifneq ($(KERNELRELEASE),)

# ---- Read by the kernel build system (kbuild) only ----
# The module is ScannerMod; the device it creates is "Scanner".
obj-m := ScannerMod.o
ScannerMod-objs := ScannerDriver.o scanner.o
ccflags-y += -DDEVNAME='"Scanner"'

else

# ---- Everything else ----
# (Kept out of kbuild's view: kbuild refuses a Makefile that sets CFLAGS.)

PATH:=/usr/bin:/bin:/sbin

name:=Scanner
module:=ScannerMod.ko
KDIR:=/lib/modules/$(shell uname -r)/build
PWD:=$(shell pwd)

UCFLAGS:=-g -Wall -Wextra -std=gnu11

# ======== Kernel side (VM only) ========

modules:
	@test -d $(KDIR) || { echo "No kernel build tree at $(KDIR):" \
	  "build the module on the VM."; exit 1; }
	$(MAKE) -C $(KDIR) M=$(PWD) modules

install: modules
	sudo rmmod $(module) || true
	sudo insmod $(module)
	sudo rm -f /dev/$(name) || true
	sudo mknod -m a+rw /dev/$(name) c $$(./getmaj $(name)) 0

uninstall:
	sudo rmmod $(module) || true
	sudo rm -f /dev/$(name) || true

TryScanner: TryScanner.c
	gcc -o $@ $< -Wall -g

KTestDevice: KTestDevice.c scancases.h
	gcc $(UCFLAGS) -o $@ KTestDevice.c -pthread

# The professor's TryScanner must print one token per line, exactly
# like tr(1), on /etc/passwd and on the harder input used by utry.
try: TryScanner utry.input
	@test -c /dev/$(name) || { echo "No /dev/$(name): run make install"; exit 1; }
	@for in in /etc/passwd utry.input; do \
	  tr ':' '\n' <$$in >try.expected; \
	  ./TryScanner <$$in >try.got || exit 1; \
	  cmp -s try.got try.expected || \
	    { echo "try: $$in: FAIL"; diff try.expected try.got | head; exit 1; }; \
	  echo "try: $$in: ok"; \
	done
	@rm -f try.got try.expected utry.input

ktest: KTestDevice
	@test -c /dev/$(name) || { echo "No /dev/$(name): run make install"; exit 1; }
	./KTestDevice

kclean:
	if [ -d $(KDIR) ]; then $(MAKE) -C $(KDIR) M=$(PWD) clean; fi
	rm -f TryScanner KTestDevice try.got try.expected

# ======== User space ========

UPROGS:=UTestScanner UTestDriver UTryScanner

UTestScanner: UTestScanner.c scanner.c scanner.h
	gcc $(UCFLAGS) -o $@ UTestScanner.c scanner.c

# The user-space driver model: udriver.c on top of ucompat.c, with
# scanner.c rebuilt so its frees go through u_free (leak accounting).
UDRIVER_OBJS:=udriver.o ucompat.o uscanner.o

udriver.o: udriver.c udriver.h ucompat.h scanner.h
	gcc $(UCFLAGS) -c -o $@ udriver.c
ucompat.o: ucompat.c ucompat.h
	gcc $(UCFLAGS) -c -o $@ ucompat.c
uscanner.o: scanner.c scanner.h ucompat.h
	gcc $(UCFLAGS) -DSCANNER_USE_UFREE -c -o $@ scanner.c

udriver: $(UDRIVER_OBJS)

UTestDriver: UTestDriver.c scancases.h udriver.h ucompat.h $(UDRIVER_OBJS)
	gcc $(UCFLAGS) -o $@ UTestDriver.c $(UDRIVER_OBJS) -pthread

UTryScanner: UTryScanner.c udriver.h ucompat.h $(UDRIVER_OBJS)
	gcc $(UCFLAGS) -o $@ UTryScanner.c $(UDRIVER_OBJS) -pthread

# Engine tests, driver-model tests, then TryScanner-style runs.
utest: $(UPROGS)
	./UTestScanner
	./UTestDriver
	./UTestScanner -t </etc/passwd >passwd.scanned
	tr ':' '\n' </etc/passwd >passwd.expected
	cmp passwd.scanned passwd.expected && echo "engine passwd: ok"
	rm -f passwd.scanned passwd.expected
	$(MAKE) --no-print-directory utry

# A harder input for utry and try: a 250-byte field (several reads
# even at max=100), empty fields, leading/trailing colons, a line of
# colons. (No blank lines or leading blanks: TryScanner's scanf skips
# those.)
utry.input:
	{ cat /etc/passwd; \
	  printf 'a::b\n:lead\ntrail:\n:::\nx\n'; \
	  printf 'long:%0250d:end\n' 0; } >$@

# UTryScanner must print one token per line, exactly like tr(1),
# for each input and each read size (TryScanner's 100, and smaller).
utry: UTryScanner utry.input
	@for in in /etc/passwd utry.input; do \
	  tr ':' '\n' <$$in >utry.expected; \
	  for max in 100 7 1; do \
	    ./UTryScanner $$max <$$in >utry.got || exit 1; \
	    cmp -s utry.got utry.expected || \
	      { echo "utry: $$in, max $$max: FAIL"; \
	        diff utry.expected utry.got | head; exit 1; }; \
	    echo "utry: $$in, max $$max: ok"; \
	  done; \
	done
	@rm -f utry.got utry.expected utry.input

VALGRIND:=valgrind --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all --error-exitcode=1 -q

uvalgrind: $(UPROGS)
	$(VALGRIND) ./UTestScanner
	$(VALGRIND) ./UTestScanner -t </etc/passwd >/dev/null
	$(VALGRIND) ./UTestDriver >/dev/null
	$(VALGRIND) ./UTryScanner </etc/passwd >/dev/null
	@echo "valgrind: no errors or leaks"

uclean:
	rm -f $(UPROGS) $(UDRIVER_OBJS) passwd.scanned passwd.expected \
	      utry.input utry.got utry.expected

.PHONY: modules install uninstall try ktest kclean \
        udriver utest utry uvalgrind uclean

endif
