#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/stat.h"
#include "user/user.h"

#define FILE_BYTES (16 * 1024)
#define CHUNK 631

static uchar buf[CHUNK];

static void check(int ok, const char *step) {
  if (!ok) {
    printf("FSTEST FAIL: %s\n", step);
    exit(1);
  }
}

static uchar pattern(int pos, int round) {
  return (pos * 17U + pos / 256U + round * 23U) & 255;
}

static void bigfile(int round) {
  const char *path = "fscheck/large";
  int fd = open(path, O_CREATE | O_TRUNC | O_RDWR);
  check(fd >= 0, "create large file");
  for (int pos = 0; pos < FILE_BYTES;) {
    int n = FILE_BYTES - pos;
    if (n > CHUNK) n = CHUNK;
    for (int i = 0; i < n; i++)
      buf[i] = pattern(pos + i, round);
    check(write(fd, buf, n) == n, "write across block boundaries");
    pos += n;
  }

  struct stat st;
  check(fstat(fd, &st) == 0 && st.type == T_FILE &&
        st.nlink == 1 && st.size == FILE_BYTES, "large file metadata");
  check(close(fd) == 0, "close writer");

  fd = open(path, O_RDONLY);
  check(fd >= 0, "reopen large file");
  for (int pos = 0; pos < FILE_BYTES;) {
    int n = read(fd, buf, CHUNK);
    check(n > 0 && n <= FILE_BYTES - pos, "read indirect blocks");
    for (int i = 0; i < n; i++)
      check(buf[i] == pattern(pos + i, round), "large file content");
    pos += n;
  }
  check(read(fd, buf, CHUNK) == 0 && close(fd) == 0, "read end of file");
  check(unlink(path) == 0 && open(path, O_RDONLY) == -1, "remove indirect file");
}

static void links(void) {
  const char *path = "fscheck/first", *alias = "fscheck/alias";
  int fd = open(path, O_CREATE | O_RDWR);
  check(fd >= 0 && write(fd, "abcd", 4) == 4, "create link source");
  check(link(path, alias) == 0 && link(path, alias) == -1, "link and reject duplicate");
  struct stat st;
  check(fstat(fd, &st) == 0 && st.nlink == 2, "link count and rollback");

  int other = open(alias, O_RDWR);
  check(other >= 0, "open alias");
  check(unlink(path) == 0 && unlink(alias) == 0, "unlink both names");
  check(open(path, O_RDONLY) == -1 && open(alias, O_RDONLY) == -1, "names removed");
  check(fstat(other, &st) == 0 && st.nlink == 0 && st.size == 4, "open inode after unlink");

  int duplicate = dup(other);
  check(duplicate >= 0 && read(other, buf, 2) == 2 &&
        memcmp(buf, "ab", 2) == 0, "read unlinked file");
  check(read(duplicate, buf, 2) == 2 && memcmp(buf, "cd", 2) == 0, "shared file offset");
  check(write(fd, "ef", 2) == 2 && read(duplicate, buf, 2) == 2 &&
        memcmp(buf, "ef", 2) == 0, "write while unlinked");
  check(close(fd) == 0 && close(other) == 0 && close(duplicate) == 0, "last close");
}

int main(int argc, char *argv[]) {
  if (argc > 2 || (argc == 2 && strcmp(argv[1], "fifo") != 0)) {
    printf("usage: fstest [fifo]\n");
    exit(1);
  }
  check(fifotest() == 0, "FIFO replacement");
  if (argc == 2)
    exit(0);

  check(mkdir("fscheck") == 0, "mkdir test directory");
  for (int round = 0; round < 3; round++)
    bigfile(round);
  printf("FSTEST PASS: 16 KiB read/write and indirect block release\n");

  links();
  printf("FSTEST PASS: hard links, dup and I/O after unlink\n");

  check(mkdir("fscheck/sub") == 0 && chdir("/fscheck/sub") == 0, "nested chdir");
  int fd = open("../sub/item", O_CREATE | O_RDWR);
  check(fd >= 0 && close(fd) == 0, "relative nested lookup");
  check(unlink("/fscheck/sub") == -1 && unlink(".") == -1 && unlink("..") == -1,
        "reject nonempty directory, dot and dot-dot");
  check(unlink("item") == 0 && chdir("../..") == 0, "relative cleanup");
  check(unlink("fscheck/sub") == 0 && unlink("fscheck") == 0, "remove empty directories");
  printf("FSTEST PASS: nested paths and directory unlink rules\n");
  printf("FSTEST ALL PASS\n");
  exit(0);
}
