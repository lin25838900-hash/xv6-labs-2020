#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int main(int argc, char *argv[]) {
  if (argc != 2) { fprintf(2, "usage: sleep N\n"); exit(1); }
  int n = atoi(argv[1]);
  if (n < 0) { fprintf(2, "sleep: N must be non-negative\n"); exit(1); }
  if (sleep(n) < 0) { fprintf(2, "sleep: syscall failed\n"); exit(1); }
  exit(0);
}
