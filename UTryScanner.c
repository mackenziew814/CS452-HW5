/*
 * UTryScanner.c -- the professor's TryScanner.c, in user space (U).
 *
 * The same program, line for line, except that each call on the
 * /dev/Scanner file descriptor is replaced by the matching call on the
 * user-space driver model (udriver.c):
 *
 *   open("/dev/Scanner", O_RDWR)   ->  u_init() + u_open(&scanner)
 *   ioctl(scanner, 0, 0)           ->  u_ioctl(scanner, 0, 0)
 *   write(scanner, buf, len)       ->  u_write(scanner, buf, len)
 *   read(scanner, buf, max)        ->  u_read(scanner, buf, max)
 *   close(scanner)                 ->  u_release(scanner) + u_exit()
 *
 * It reads lines from standard input and prints each ":"-separated
 * token on its own line, so its output should match tr ':' '\n'.
 *
 *   ./UTryScanner [max] <file
 *
 * The optional max (default 100, as in TryScanner.c) is the read()
 * size; small values exercise tokens that take several reads.
 * Nothing here touches the kernel.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ucompat.h"
#include "udriver.h"

#define ERR(s) err(s,__FILE__,__LINE__)

static void err(char *s, char *file, int line) {
  fprintf(stderr,"%s:%d: %s\n",file,line,s);
  exit(1);
}

int main(int argc, char *argv[]) {
  enum {maxmax=100};
  int max=maxmax;
  char buf[maxmax+1];
  int len;

  if (argc>1) {
    max=atoi(argv[1]);
    if (max<1 || max>maxmax)
      ERR("max must be from 1 to 100");
  }

  UFile *scanner;
  if (u_init() || u_open(&scanner))
    ERR("open() failed");

  if (u_ioctl(scanner,0,0))
    ERR("ioctl() for separators failed");
  if (u_write(scanner,":",1)!=1)
    ERR("write() of separators failed");

  for (char *line; scanf("%m[^\n]\n",&line)!=EOF;) {
    len=strlen(line);
    if (len!=u_write(scanner,line,len))
      ERR("write() of data failed");
    free(line);
    while ((len=u_read(scanner,buf,max))>=0) {
      buf[len]=0;
      printf("%s%s",buf,(len ? "" : "\n"));
    }
  }

  u_release(scanner);
  u_exit();
  if (u_outstanding()!=0)
    ERR("driver model leaked memory");
  return 0;
}
