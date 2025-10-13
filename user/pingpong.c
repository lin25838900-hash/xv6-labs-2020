// user/pingpong.c
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(void)
{
  int p2c[2], c2p[2];
  if (pipe(p2c) < 0 || pipe(c2p) < 0) {
    fprintf(2, "pipe failed\n");
    exit(1);
  }

  int pid = fork();
  if (pid < 0) {
    fprintf(2, "fork failed\n");
    exit(1);
  }

  if (pid == 0) {
    // ---- child ----
    // 只保留：读 p2c[0]、写 c2p[1]
    close(p2c[1]);            // TODO: 关闭不用的父->子写端
    close(c2p[0]);            // TODO: 关闭不用的子->父读端

    char ch;
    if (read(p2c[0], &ch, 1) != 1) {
      fprintf(2, "child read failed\n");
      exit(1);
    }
    printf("%d: received ping\n", getpid());   // TODO: 打印格式固定

    if (write(c2p[1], "x", 1) != 1) {
      fprintf(2, "child write failed\n");
      exit(1);
    }

    close(p2c[0]);            // TODO: 收尾关闭
    close(c2p[1]);            // TODO
    exit(0);
  } else {
    // ---- parent ----
    // 只保留：写 p2c[1]、读 c2p[0]
    close(p2c[0]);            // TODO: 关闭不用的父->子读端
    close(c2p[1]);            // TODO: 关闭不用的子->父写端

    if (write(p2c[1], "x", 1) != 1) {
      fprintf(2, "parent write failed\n");
      exit(1);
    }

    char ch;
    if (read(c2p[0], &ch, 1) != 1) {
      fprintf(2, "parent read failed\n");
      exit(1);
    }
    printf("%d: received pong\n", getpid());   // TODO

    close(p2c[1]);            // TODO: 收尾关闭
    close(c2p[0]);            // TODO
    wait(0);                  // TODO: 等子进程
    exit(0);                  // TODO
  }
}
