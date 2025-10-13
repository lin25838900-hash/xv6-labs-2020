// user/find.c
#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fs.h"
#include "user/user.h"

static void
find(char *path, char *target)
{
  char buf[512], *p;
  int fd;
  struct stat st;
  struct dirent de;

  fd = open(path, 0);
  if (fd < 0) {
    fprintf(2, "find: cannot open %s\n", path);
    return;
  }
  if (fstat(fd, &st) < 0) {
    fprintf(2, "find: cannot stat %s\n", path);
    close(fd);
    return;
  }

  if (st.type == T_FILE) {
    // 取 basename，与 target 比较
    char *base = path + strlen(path);
    while (base > path && *(base - 1) != '/')
      base--;
    if (strcmp(base, target) == 0)
      printf("%s\n", path);
    close(fd);
    return;
  }

  if (st.type != T_DIR) {
    close(fd);
    return;
  }

  // path + '/' + name(DIRSIZ) + '\0'
  if (strlen(path) + 1 + DIRSIZ + 1 > sizeof(buf)) {
    fprintf(2, "find: path too long\n");
    close(fd);
    return;
  }

  strcpy(buf, path);
  p = buf + strlen(buf);
  *p++ = '/';

  while (read(fd, &de, sizeof(de)) == sizeof(de)) {
    if (de.inum == 0) continue;

    // 跳 "." 和 ".."
    if ((de.name[0] == '.' && de.name[1] == 0) ||
        (de.name[0] == '.' && de.name[1] == '.' && de.name[2] == 0))
      continue;

    // 目录项名是定长 DIRSIZ，可能没有 '\0'；必须手动补
    memmove(p, de.name, DIRSIZ);
    p[DIRSIZ] = 0;

    find(buf, target);
  }

  close(fd);
}

int
main(int argc, char *argv[])
{
  if (argc != 3) {
    fprintf(2, "usage: find <path> <target>\n");
    exit(1);
  }
  find(argv[1], argv[2]);
  exit(0);
}
