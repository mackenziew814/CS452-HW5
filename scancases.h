#ifndef SCANCASES_H
#define SCANCASES_H

/*
 * scancases.h -- a table of scanning test cases, as data only.
 *
 * Each case: on a fresh instance, set the separators (ioctl 0, then
 * write), write the data, then read with the given count until end of
 * data. The expected result is a transcript of the read() results:
 *   [xyz]  a chunk of a token (bytes other than printable ASCII, and
 *          the characters [ ] \, are shown as \xHH)
 *   |      end of token (read returned 0)
 *   $      end of data  (read returned -1)
 *
 * Separators and data carry explicit lengths, so embedded NULs count.
 * The table is shared so every environment runs identical cases.
 */

#include <stddef.h>

/* A string literal and its length, so embedded NULs are kept. */
#define SC(lit) lit, sizeof(lit) - 1

typedef struct {
  const char *name;
  const char *seps;  size_t nseps;
  const char *data;  size_t ndata;
  size_t count;
  const char *want;
} ScanCase;

static const ScanCase scan_cases[] = {
  /* Basic token boundaries */
  { "simple tokens",           SC(":"),   SC("a:bc"),   100, "[a]|[bc]|$" },
  { "single token",            SC(":"),   SC("abc"),    100, "[abc]|$" },
  { "consecutive separators",  SC(":"),   SC("a::b"),   100, "[a]||[b]|$" },
  { "leading separator",       SC(":"),   SC(":a"),     100, "|[a]|$" },
  { "trailing separator",      SC(":"),   SC("a:"),     100, "[a]||$" },
  { "only a separator",        SC(":"),   SC(":"),      100, "||$" },
  { "only separators",         SC(":"),   SC("::"),     100, "|||$" },
  { "empty data",              SC(":"),   SC(""),       100, "$" },
  { "several separators",      SC(" ,"),  SC("a,b c"),  100, "[a]|[b]|[c]|$" },
  { "duplicate separators",    SC(":::"), SC("a:b"),    100, "[a]|[b]|$" },
  { "empty separator set",     SC(""),    SC("a:b c"),  100, "[a:b c]|$" },

  /* The examples from lecture */
  { "lecture: two spaces",     SC(" "),   SC("The  quick brown fox"), 100,
    "[The]||[quick]|[brown]|[fox]|$" },
  { "lecture: count 1",        SC(" "),   SC("The"),    1, "[T][h][e]|$" },
  { "passwd-like line",        SC(":"),
    SC("u:x:1000:1000::/home/u:/bin/bash"), 100,
    "[u]|[x]|[1000]|[1000]||[/home/u]|[/bin/bash]|$" },

  /* Partial reads: a token longer than count takes several reads */
  { "token longer than count", SC(":"),   SC("abcde"),  2, "[ab][cd][e]|$" },
  { "token equal to count",    SC(":"),   SC("abcd:e"), 4, "[abcd]|[e]|$" },
  { "count 1, two tokens",     SC(":"),   SC("ab:c"),   1, "[a][b]|[c]|$" },
  { "count 1, empty token",    SC(":"),   SC("a::b"),   1, "[a]||[b]|$" },
  { "count larger than data",  SC(":"),   SC("ab"),     1000, "[ab]|$" },

  /* NUL (0x00) is an ordinary byte */
  { "NUL is a separator",      SC("\0"),  SC("a\0b"),   100, "[a]|[b]|$" },
  { "NUL separator, trailing", SC("\0"),  SC("a\0"),    100, "[a]||$" },
  { "NUL in data, not a sep",  SC(":"),   SC("a\0b:c"), 100, "[a\\x00b]|[c]|$" },
  { "NULs only, not a sep",    SC(":"),   SC("\0\0"),   100, "[\\x00\\x00]|$" },
  { "NUL among separators",    SC("\0:"), SC("a:b\0c"), 100, "[a]|[b]|[c]|$" },
  { "separator after a NUL",   SC("\0x"), SC("axb"),    100, "[a]|[b]|$" },
  { "data after a NUL",        SC(":"),   SC("ab\0\0:cd"), 100,
    "[ab\\x00\\x00]|[cd]|$" },
  { "NUL split by count",      SC(":"),   SC("a\0b"),   1,
    "[a][\\x00][b]|$" },

  /* Bytes above 0x7F */
  { "high-byte separator",     SC("\xff"), SC("a\xff" "b"), 100, "[a]|[b]|$" },
  { "high bytes in data",      SC(":"),   SC("\xe9t\xe9"), 100,
    "[\\xE9t\\xE9]|$" },
};

enum { N_SCAN_CASES = sizeof(scan_cases) / sizeof(scan_cases[0]) };

#endif
