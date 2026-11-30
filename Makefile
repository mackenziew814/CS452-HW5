# Makefile for the Scanner assignment.
#
# Naming convention:
#   U*  user-space programs and targets (no kernel involvement at all)
#   K*  kernel-side programs and targets (added later, on the VM)
#
# User-space targets:
#   make utest       build and run every user-space test
#   make uvalgrind   run the user-space tests under valgrind (leak check)
#   make uclean      remove user-space build products

CFLAGS:=-g -Wall -Wextra -std=gnu11

UPROGS:=UTestScanner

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

# Engine tests, then check TryScanner-style output on /etc/passwd
# against tr(1), which also prints one field per line.
utest: $(UPROGS)
	./UTestScanner
	./UTestScanner -t </etc/passwd >passwd.scanned
	tr ':' '\n' </etc/passwd >passwd.expected
	cmp passwd.scanned passwd.expected && echo "passwd: ok"
	rm -f passwd.scanned passwd.expected

VALGRIND:=valgrind --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all --error-exitcode=1 -q

uvalgrind: $(UPROGS)
	$(VALGRIND) ./UTestScanner
	$(VALGRIND) ./UTestScanner -t </etc/passwd >/dev/null
	@echo "valgrind: no errors or leaks"

uclean:
	rm -f $(UPROGS) $(UDRIVER_OBJS) passwd.scanned passwd.expected

.PHONY: all udriver utest uvalgrind uclean
