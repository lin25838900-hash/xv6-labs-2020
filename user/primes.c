// user/primes.c
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// 筛选质数的函数，接收一个管道作为参数
void sieve(int pleft[2]) {
    // 从左邻居读取整数
    int p;
    read(pleft[0], &p, sizeof(p));
    if (p == -1) {
        exit(0);  // 如果读取到-1，表示结束，退出进程
    }
    printf("prime %d\n", p);  // 此时接收到的数字肯定是质数

    // 创建一个新的管道
    int pright[2];
    pipe(pright);

    if (fork() == 0) {        // 右邻居进程分支
        close(pright[1]);     // 右邻居用不到写端，关闭
        close(pleft[0]);      // 右邻居用不到左管道的读端，关闭
        sieve(pright);        // 递归调用筛选函数
    } else {                  // 当前进程（父/中间进程）分支
        close(pright[0]);     // 当前进程用不到新管道的读端，关闭
        // 从左邻居继续接收数字
        int buf;
        while (read(pleft[0], &buf, sizeof(buf)) && buf != -1) {
            if (buf % p != 0) {                         // 若数字不是p的倍数
                write(pright[1], &buf, sizeof(buf));    // 写入右管道给下一个进程
            }
        }

        // 传递结束标志给右邻居
        buf = -1;
        write(pright[1], &buf, sizeof(buf));
        wait(0);  // 等待右邻居进程结束
        exit(0);
    }
}

int main(int argc, char **argv) {
    // 创建初始管道
    int input_pipe[2];
    pipe(input_pipe);

    if (fork() == 0) {             // 第一个子进程（右邻居）
        close(input_pipe[1]);      // 子进程用不到初始管道的写端，关闭
        sieve(input_pipe);         // 启动筛选流程
        exit(0);
    } else {                       // 父进程
        close(input_pipe[0]);      // 父进程用不到初始管道的读端，关闭
        // 向初始管道写入 2~35 的整数
        int i;
        for (i = 2; i <= 35; i++) {
            write(input_pipe[1], &i, sizeof(i));
        }
        // 写入结束标志
        i = -1;
        write(input_pipe[1], &i, sizeof(i));
    }
    wait(0);  // 等待直接子进程结束（间接子进程由 sieve 内的 wait 处理）
    exit(0);  // 父进程退出
}