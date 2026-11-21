#include "kernel/types.h"
#include "user/user.h"

char *__real_gets(char *buf, int max);

// Only the Lab5 shell links this adapter. Its parser expects a line without CR/LF.
char *__wrap_gets(char *buf, int max) {
  char *line = __real_gets(buf, max);
  uint n = strlen(line);
  if (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[n - 1] = '\0';
  return line;
}
