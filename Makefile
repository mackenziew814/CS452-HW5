# Makefile for the Scanner assignment.
#
# Naming convention:
#   U*  user-space programs and targets (no kernel involvement at all)
#   K*  kernel-side programs and targets (added later, on the VM)
#
# User-space targets:
#   make utest       build and run every user-space test
#                    (UTestScanner: engine; UTestDriver: driver model;
#                    then utry)
#   make utry        run UTryScanner (TryScanner.c on the driver model)
#                    and compare its output with tr(1)
#   make uvalgrind   run the user-space tests under valgrind (leak check)
#   make uclean      remove user-space build products

CFLAGS:=-g -Wall -Wextra -std=gnu11

UPROGS:=UTestScanner UTestDriver UTryScanner

all: $(UPROGS)

UTestScanner: UTestScanner.c scanner.c scanner.h
	gcc $(CFLAGS) -o $@ UTestScanner.c scanner.c

# The user-space driver model: udriver.c on top of ucompat.c, with
# scanner.c rebuilt so its frees go through u_free (leak accounting).
UDRIVER_OBJS:=udriver.o ucompat.o uscanner.o

udriver.o: udriver.c udriver.h ucompat.h scanner.h
	gcc $(CFLAGS) -c -o $@ udriver.c
ucompat.o: ucompat.c ucompat.h
	gcc $(CFLAGS) -c -o $@ ucompat.c
uscanner.o: scanner.c scanner.h ucompat.h
	gcc $(CFLAGS) -DSCANNER_USE_UFREE -c -o $@ scanner.c

udriver: $(UDRIVER_OBJS)

UTestDriver: UTestDriver.c scancases.h udriver.h ucompat.h $(UDRIVER_OBJS)
	gcc $(CFLAGS) -o $@ UTestDriver.c $(UDRIVER_OBJS) -pthread

UTryScanner: UTryScanner.c udriver.h ucompat.h $(UDRIVER_OBJS)
	gcc $(CFLAGS) -o $@ UTryScanner.c $(UDRIVER_OBJS) -pthread

# Engine tests, driver-model tests, then TryScanner-style runs.
utest: $(UPROGS)
	./UTestScanner
	./UTestDriver
	./UTestScanner -t </etc/passwd >passwd.scanned
	tr ':' '\n' </etc/passwd >passwd.expected
	cmp passwd.scanned passwd.expected && echo "engine passwd: ok"
	rm -f passwd.scanned passwd.expected
	$(MAKE) --no-print-directory utry

# A harder input for utry: a 250-byte field (several reads even at
# max=100), empty fields, leading/trailing colons, a line of colons.
# (No blank lines or leading blanks: TryScanner's scanf skips those.)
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

.PHONY: all udriver utest utry uvalgrind uclean
