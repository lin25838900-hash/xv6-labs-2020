// user/xargs.c
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fs.h"

static void run(char *prog, char **args) {
  int pid = fork();
  if (pid < 0) {
    fprintf(2, "xargs: fork failed\n");
    exit(1);
  }
  if (pid == 0) {             // child
    exec(prog, args);
    fprintf(2, "xargs: exec %s failed\n", prog);
    exit(1);
  }
  // parent returns, later wait()
}

int
main(int argc, char *argv[])
{
  if (argc < 2) {
    fprintf(2, "usage: xargs <prog> [fixed-args...]\n");
    exit(1);
  }

  // 1) 固定参数拷到 argsbuf
  char *argsbuf[128];
  int i;
  for (i = 1; i < argc; i++)
    argsbuf[i-1] = argv[i];
  char **base = &argsbuf[argc-1];   // 固定参数后的起点
  char **pa = base;

  // 2) 读取 stdin，切 token 写入 buf
  char buf[2048];
  char *p = buf, *last = buf;
  int n;
  while ((n = read(0, p, 1)) == 1) {
    if (*p == ' ' || *p == '\t' || *p == '\n') {
      // 跳过空 token
      if (p > last) {
        *p = '\0';
        *pa++ = last;                // 新增一个参数
      }
      // 碰到换行：触发执行
      if (*p == '\n' && pa != base) {
        *pa = 0;                     // 结尾 NUL
        run(argv[1], argsbuf);
        pa = base;                   // 重置
      }
      p++; last = p;
    } else {
      p++;
      // 可加入溢出检查：if (p - buf >= sizeof(buf)) { ... }
    }
  }

  // 3) EOF：收尾
  if (p > last) {                    // 尾部还有一个 token
    *p = '\0';
    *pa++ = last;
  }
  if (pa != base) {
    *pa = 0;
    run(argv[1], argsbuf);
  }

  // 4) 等子进程
  while (wait(0) != -1) { }
  exit(0);
}
