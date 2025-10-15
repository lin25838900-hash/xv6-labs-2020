// 引入必要的头文件：分别包含系统参数、数据类型、内存布局、ELF格式、RISC-V架构、工具函数、文件系统相关定义
#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"

/*
 * 内核全局页表：RISC-V Sv39 三级页表的根指针
 * 作用：内核态访问虚拟地址时，通过该页表将虚拟地址转换为物理地址
 */
pagetable_t kernel_pagetable; 

/*
 * 外部符号：由链接脚本 kernel.ld 定义，指向内核代码段的结束地址
 * 用途：区分内核代码段（只读可执行）和数据段（可读写）
 */
extern char etext[];  

/*
 * 外部符号：指向 trampoline.S 汇编代码的起始地址
 * 作用：trampoline 是用户态/内核态切换的跳板代码（异常进入/返回）
 * 必须映射到虚拟地址空间最高页 TRAMPOLINE，确保切换时地址固定可用
 */
extern char trampoline[];


// 函数功能：创建并初始化内核页表，建立关键资源的虚拟地址→物理地址映射
void
kvminit()
{
  // 1. 分配1页物理内存作为内核页表的根表（L2级页表），并清零（避免残留数据导致映射错误）
  kernel_pagetable = (pagetable_t) kalloc();  // kalloc()：内核物理内存分配函数，返回空闲页的物理地址
  memset(kernel_pagetable, 0, PGSIZE);        // PGSIZE：内存页大小（默认4096字节）

  // 2. 映射硬件设备寄存器（虚拟地址=物理地址，避免地址转换偏移，权限为读写）
  kvmmap(UART0, UART0, PGSIZE, PTE_R | PTE_W);  // UART0：串口设备寄存器地址，用于串口通信
  kvmmap(VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);  // VIRTIO0：虚拟磁盘设备寄存器地址，用于磁盘I/O
  kvmmap(CLINT, CLINT, 0x10000, PTE_R | PTE_W);     // CLINT：核心本地中断控制器，用于定时器/IPI中断
  kvmmap(PLIC, PLIC, 0x400000, PTE_R | PTE_W);      // PLIC：平台级中断控制器，用于外部设备中断（如磁盘/串口）

  // 3. 映射内核代码段：虚拟地址从 KERNBASE（内核虚拟地址起始）到 etext（代码段结束）
  // 权限：PTE_R（可读）| PTE_X（可执行），代码段禁止写入
  kvmmap(KERNBASE, KERNBASE, (uint64)etext-KERNBASE, PTE_R | PTE_X);

  // 4. 映射内核数据段+可分配内存：从 etext（代码段结束）到 PHYSTOP（内核可管理的物理内存上限）
  // 权限：PTE_R（可读）| PTE_W（可写），数据段允许读写
  kvmmap((uint64)etext, (uint64)etext, PHYSTOP-(uint64)etext, PTE_R | PTE_W);

  // 5. 映射 trampoline 跳板代码：虚拟地址 TRAMPOLINE（最高页）→ 物理地址 trampoline
  // 权限：PTE_R（可读）| PTE_X（可执行），跳板代码仅需执行权限
  kvmmap(TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);
}

// 函数功能：将当前硬件线程（hart）的页表切换为内核页表，并刷新TLB
void
kvminithart()
{
  // 1. 写入 satp 寄存器：satp 是RISC-V页表控制寄存器，MAKE_SATP()将页表物理地址转换为satp格式
  w_satp(MAKE_SATP(kernel_pagetable));  // w_satp()：封装的寄存器写入函数，避免直接汇编操作

  // 2. 刷新TLB（Translation Lookaside Buffer）：TLB是地址转换缓存，切换页表后需清空旧缓存
  // 确保后续地址转换使用新的内核页表
  sfence_vma();
}

/*
 * 函数功能：在页表中递归查找虚拟地址 va 对应的页表项（PTE）
 * 参数说明：
 *   pagetable：待查找的页表根指针
 *   va：目标虚拟地址
 *   alloc：是否自动分配缺失的中间页表（1=分配，0=不分配）
 * 返回值：找到的PTE指针；若alloc=0且中间页表缺失，返回NULL
 * 
 * RISC-V Sv39 页表结构：
 *   虚拟地址（64位）拆分：[39-63]（全0）|[30-38]（L2索引）|[21-29]（L1索引）|[12-20]（L0索引）|[0-11]（页内偏移）
 *   每级页表含512个PTE（64位），通过索引定位下一级页表或物理页
 */
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if(va >= MAXVA)  // MAXVA：最大虚拟地址（Sv39为2^39），超过则地址非法
    panic("walk");  // panic()：内核致命错误函数，打印信息并终止

  // 从顶层（L2级）向下遍历到L1级，L0级在循环外处理
  for(int level = 2; level > 0; level--) {
    // 计算当前级的页表项索引：PX(level, va)是宏，提取va中对应层级的9位索引
    pte_t *pte = &pagetable[PX(level, va)];//pte是页表项内容（物理页号+权限标志），读写PTE来建/查/删映射。
    
    if(*pte & PTE_V) {  // PTE_V：PTE有效位，为1表示该PTE指向子页表
      // 将PTE中的物理地址转换为页表指针，继续遍历下一级
      pagetable = (pagetable_t)PTE2PA(*pte);  // PTE2PA()：提取PTE中的物理页基址
    } else {
      // 若PTE无效，且不需要分配/分配失败，返回NULL
      if(!alloc || (pagetable = (pde_t*)kalloc()) == 0)
        return 0;
      // 分配新的中间页表后，清零（避免残留数据）
      memset(pagetable, 0, PGSIZE);
      // 设置当前PTE：指向新分配的子页表 + 有效位
      *pte = PA2PTE(pagetable) | PTE_V;  // PA2PTE()：将物理地址转换为PTE格式
    }
  }
  // 遍历到L0级，返回目标va对应的叶子PTE指针
  return &pagetable[PX(0, va)];
}

/*
 * 函数功能：将用户态虚拟地址 va 转换为物理地址（仅用于用户页表）
 * 参数说明：
 *   pagetable：用户页表根指针
 *   va：用户态虚拟地址
 * 返回值：对应的物理地址；若映射不存在/无权限，返回0
 */
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if(va >= MAXVA)  // 虚拟地址越界，返回0
    return 0;

  // 查找PTE，不分配中间页表（alloc=0）
  pte = walk(pagetable, va, 0);
  if(pte == 0)          // PTE不存在，返回0
    return 0;
  if((*pte & PTE_V) == 0)  // PTE无效，返回0
    return 0;
  if((*pte & PTE_U) == 0)  // PTE_U：用户态访问位，为0表示仅内核可访问，返回0
    return 0;

  // 提取PTE中的物理地址并返回
  pa = PTE2PA(*pte);
  return pa;
}

/*
 * 函数功能：封装函数，为内核页表建立虚拟地址→物理地址映射
 * 参数说明：
 *   va：虚拟地址起始（内核空间）
 *   pa：物理地址起始
 *   sz：映射的内存大小（字节，需是PGSIZE整数倍）
 *   perm：PTE权限（如PTE_R|PTE_W）
 * 错误处理：若映射失败（如内存不足），调用panic()终止内核（内核映射失败是致命错误）
 */
void
kvmmap(uint64 va, uint64 pa, uint64 sz, int perm)
{
  if(mappages(kernel_pagetable, va, sz, pa, perm) != 0)
    panic("kvmmap");
}

/*
 * 函数功能：将内核虚拟地址 va 转换为物理地址（仅用于内核栈等需直接访问物理地址的场景）
 * 参数说明：va 需是页对齐的（va % PGSIZE == 0）
 * 返回值：对应的物理地址
 */
uint64
kvmpa(uint64 va)
{
  uint64 off = va % PGSIZE;  // 计算页内偏移（va页对齐时off=0，此处兼容非对齐情况）
  pte_t *pte;
  uint64 pa;
  
  // 查找内核页表中的PTE，不分配中间页表
  pte = walk(kernel_pagetable, va, 0);
  if(pte == 0)          // PTE不存在，内核错误
    panic("kvmpa");
  if((*pte & PTE_V) == 0)  // PTE无效，内核错误
    panic("kvmpa");

  // 物理页基址 + 页内偏移 = 最终物理地址
  pa = PTE2PA(*pte);
  return pa + off;
}

/*
 * 函数功能：在指定页表中，为一段虚拟地址范围建立到物理地址范围的映射
 * 参数说明：
 *   pagetable：目标页表根指针
 *   va：虚拟地址起始（可非页对齐）
 *   size：映射大小（字节）
 *   pa：物理地址起始（需与va的页内偏移一致）
 *   perm：PTE权限（如PTE_R|PTE_W|PTE_U）
 * 返回值：0=成功，-1=失败（如中间页表分配失败）
 */
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;  // a：当前处理的虚拟页地址；last：最后一个虚拟页地址
  pte_t *pte;

  // 1. 将虚拟地址起始和结束地址向下对齐到页（确保按页粒度处理）
  a = PGROUNDDOWN(va);                // PGROUNDDOWN(x)：x向下对齐到最近的页边界
  last = PGROUNDDOWN(va + size - 1);  // 计算最后一个虚拟页的地址

  // 2. 逐页建立映射
  for(;;){
    // 查找当前虚拟页的PTE，自动分配中间页表（alloc=1）
    if((pte = walk(pagetable, a, 1)) == 0)
      return -1;  // 中间页表分配失败，返回错误
    if(*pte & PTE_V)  // 该虚拟页已存在映射（重复映射是错误）
      panic("remap");
    
    // 设置PTE：物理地址 + 权限 + 有效位
    *pte = PA2PTE(pa) | perm | PTE_V;

    if(a == last)  // 处理完最后一页，退出循环
      break;
    a += PGSIZE;   // 下一个虚拟页
    pa += PGSIZE;  // 对应的下一个物理页（虚拟页与物理页一一对应）
  }
  return 0;  // 所有页映射成功
}

/*
 * 函数功能：取消指定页表中一段虚拟地址的映射，可选释放物理内存
 * 参数说明：
 *   pagetable：目标页表根指针
 *   va：虚拟地址起始（需页对齐）
 *   npages：要取消映射的页数
 *   do_free：是否释放对应的物理内存（1=释放，0=仅取消映射）
 */
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a;  // 当前处理的虚拟页地址
  pte_t *pte;

  if((va % PGSIZE) != 0)  // 虚拟地址必须页对齐，否则错误
    panic("uvmunmap: not aligned");

  // 逐页取消映射
  for(a = va; a < va + npages*PGSIZE; a += PGSIZE){
    // 查找PTE，不分配中间页表
    if((pte = walk(pagetable, a, 0)) == 0)
      panic("uvmunmap: walk");  // PTE不存在，错误（应先建立映射再取消）
    if((*pte & PTE_V) == 0)
      panic("uvmunmap: not mapped");  // PTE无效，错误
    if(PTE_FLAGS(*pte) == PTE_V)
      panic("uvmunmap: not a leaf");  // 该PTE是中间页表（非叶子页），错误

    // 若需要释放物理内存，提取物理地址并调用kfree()
    if(do_free){
      uint64 pa = PTE2PA(*pte);
      kfree((void*)pa);  // kfree()：释放物理内存页
    }

    *pte = 0;  // 清除PTE（标记为无效）
  }
}

/*
 * 函数功能：创建一个空的用户页表（仅初始化根表，无任何映射）
 * 返回值：用户页表根指针；0=内存不足（分配根表失败）
 */
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  // 分配1页物理内存作为用户页表根表（L2级）
  pagetable = (pagetable_t) kalloc();
  if(pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);  // 清零根表，避免残留数据
  return pagetable;
}

/*
 * 函数功能：为用户页表初始化虚拟地址0处的内存，加载初始代码（如initcode）
 * 参数说明：
 *   pagetable：用户页表根指针
 *   src：初始代码的源地址（内核空间）
 *   sz：初始代码大小（必须小于PGSIZE，避免跨页）
 */
void
uvminit(pagetable_t pagetable, uchar *src, uint sz)
{
  char *mem;

  if(sz >= PGSIZE)  // 初始代码不能超过一页，否则错误
    panic("inituvm: more than a page");
  
  // 1. 分配1页物理内存，用于存储用户初始代码
  mem = kalloc();
  memset(mem, 0, PGSIZE);  // 清零内存（初始化BSS段）

  // 2. 建立映射：虚拟地址0 → 物理地址mem，权限：读写执行+用户态
  mappages(pagetable, 0, PGSIZE, (uint64)mem, PTE_W|PTE_R|PTE_X|PTE_U);

  // 3. 将初始代码从内核空间src复制到用户物理内存mem
  memmove(mem, src, sz);
}

/*
 * 函数功能：扩展用户进程的地址空间（从oldsz增长到newsz）
 * 参数说明：
 *   pagetable：用户页表根指针
 *   oldsz：原地址空间大小（字节）
 *   newsz：新地址空间大小（字节，需>=oldsz）
 * 返回值：新地址空间大小（成功）；0（失败，如内存不足）
 */
uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  char *mem;
  uint64 a;  // 当前处理的虚拟页地址

  if(newsz < oldsz)  // 若newsz小于oldsz，无需扩展，返回原大小
    return oldsz;

  // 将原大小向上对齐到页（从页边界开始扩展）
  oldsz = PGROUNDUP(oldsz);  // PGROUNDUP(x)：x向上对齐到最近的页边界

  // 逐页分配物理内存并建立映射
  for(a = oldsz; a < newsz; a += PGSIZE){
    // 分配1页物理内存
    mem = kalloc();
    if(mem == 0){  // 内存不足，回滚已分配的页
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, PGSIZE);  // 清零内存（初始化新页）

    // 建立映射：虚拟地址a → 物理地址mem，权限：读写执行+用户态
    if(mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_W|PTE_X|PTE_R|PTE_U) != 0){
      kfree(mem);  // 映射失败，释放该页内存
      uvmdealloc(pagetable, a, oldsz);  // 回滚已分配的页
      return 0;
    }
  }
  return newsz;  // 扩展成功，返回新大小
}

/*
 * 函数功能：缩小用户进程的地址空间（从oldsz缩减到newsz）
 * 参数说明：
 *   pagetable：用户页表根指针
 *   oldsz：原地址空间大小（字节）
 *   newsz：新地址空间大小（字节，需<=oldsz）
 * 返回值：新地址空间大小
 */
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if(newsz >= oldsz)  // 若newsz大于等于oldsz，无需缩减，返回原大小
    return oldsz;

  // 计算需要取消映射的页数（仅处理页对齐后的差异）
  if(PGROUNDUP(newsz) < PGROUNDUP(oldsz)){
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    // 取消映射并释放物理内存（do_free=1）
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;  // 返回新大小
}

/*
 * 函数功能：递归释放页表的所有层级（根表→L2→L1→L0）
 * 前提条件：所有叶子PTE（指向物理页的PTE）已被清除（否则panic）
 * 参数说明：pagetable：待释放的页表根指针
 */
void
freewalk(pagetable_t pagetable)
{
  // 遍历页表的512个PTE（RISC-V Sv39每级页表含512个PTE）
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    // 若PTE有效，且是中间页表（无R/W/X权限，仅指向子页表）
    if((pte & PTE_V) && (pte & (PTE_R|PTE_W|PTE_X)) == 0){
      uint64 child = PTE2PA(pte);  // 子页表的物理地址
      freewalk((pagetable_t)child);  // 递归释放子页表
      pagetable[i] = 0;  // 清除当前PTE（标记为无效）
    } else if(pte & PTE_V){
      // 若PTE有效但不是中间页表（是叶子页），说明未提前清除，错误
      panic("freewalk: leaf");
    }
  }
  kfree((void*)pagetable);  // 释放当前页表（根表/中间页表）
}

/*
 * 函数功能：释放用户进程的所有内存和页表
 * 参数说明：
 *   pagetable：用户页表根指针
 *   sz：用户地址空间大小（字节）
 */
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if(sz > 0)
    // 1. 取消用户内存映射并释放物理内存（从虚拟地址0开始，共PGROUNDUP(sz)/PGSIZE页）
    uvmunmap(pagetable, 0, PGROUNDUP(sz)/PGSIZE, 1);
  // 2. 递归释放页表的所有层级
  freewalk(pagetable);
}

/*
 * 函数功能：将父进程的页表和物理内存复制到子进程的页表（用于fork系统调用）
 * 参数说明：
 *   old：父进程页表根指针
 *   new：子进程页表根指针（需提前通过uvmcreate()创建）
 *   sz：需复制的地址空间大小（字节）
 * 返回值：0=成功，-1=失败（如内存不足）
 */
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  pte_t *pte;
  uint64 pa, i;  // i：当前处理的虚拟页地址
  uint flags;    // 父进程PTE的权限标志
  char *mem;

  // 逐页复制父进程的内存和映射
  for(i = 0; i < sz; i += PGSIZE){
    // 查找父进程的PTE，不分配中间页表
    if((pte = walk(old, i, 0)) == 0)
      panic("uvmcopy: pte should exist");  // 父进程应存在该映射，否则错误
    if((*pte & PTE_V) == 0)
      panic("uvmcopy: page not present");  // 父进程PTE应有效，否则错误

    // 提取父进程的物理地址和PTE权限
    pa = PTE2PA(*pte);
    flags = PTE_FLAGS(*pte);  // PTE_FLAGS()：提取PTE中的权限位

    // 分配1页物理内存，用于存储子进程的页数据
    if((mem = kalloc()) == 0)
      goto err;  // 内存不足，跳转到错误处理

    // 1. 复制父进程物理页的数据到子进程物理页
    memmove(mem, (char*)pa, PGSIZE);
    // 2. 为子进程建立映射：虚拟地址i → 物理地址mem，权限与父进程一致
    if(mappages(new, i, PGSIZE, (uint64)mem, flags) != 0){
      kfree(mem);  // 映射失败，释放该页内存
      goto err;    // 跳转到错误处理
    }
  }
  return 0;  // 所有页复制成功

err:
  // 错误处理：回滚子进程已分配的页（取消映射并释放物理内存）
  uvmunmap(new, 0, i / PGSIZE, 1);
  return -1;  // 返回失败
}

/*
 * 函数功能：清除用户页表中指定虚拟地址的“用户态访问权限”（PTE_U位）
 * 用途：用于用户栈的“保护页”，防止栈溢出时访问非法内存（内核可访问，用户不可访问）
 * 参数说明：pagetable：用户页表根指针；va：目标虚拟地址（需页对齐）
 */
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  
  // 查找PTE，不分配中间页表
  pte = walk(pagetable, va, 0);
  if(pte == 0)
    panic("uvmclear");  // PTE不存在，错误

  // 清除PTE_U位：*pte &= ~PTE_U → 用户态无法访问该页
  *pte &= ~PTE_U;
}

/*
 * 函数功能：从内核地址空间复制数据到用户地址空间
 * 参数说明：
 *   pagetable：用户页表根指针
 *   dstva：用户态目标虚拟地址（数据写入地址）
 *   src：内核态源地址（数据读取地址）
 *   len：需复制的字节数
 * 返回值：0=成功，-1=失败（如用户地址无映射）
 */
int
copyout(pagetable_t pagetable, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;  // n：当前页可复制的字节数；va0：当前页的虚拟地址；pa0：当前页的物理地址

  while(len > 0){
    // 1. 将目标虚拟地址向下对齐到页，获取当前页的虚拟地址
    va0 = PGROUNDDOWN(dstva);
    // 2. 将用户虚拟地址转换为物理地址（检查映射和权限）
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;  // 映射不存在或无权限，返回错误

    // 3. 计算当前页内可复制的字节数（不超过页大小，不超过剩余长度）
    n = PGSIZE - (dstva - va0);  // 页内剩余空间
    if(n > len)
      n = len;  // 剩余长度不足时，取剩余长度

    // 4. 从内核src复制n字节到用户物理地址（pa0 + 页内偏移）
    memmove((void *)(pa0 + (dstva - va0)), src, n);

    // 5. 更新剩余长度、内核源地址、用户目标地址
    len -= n;
    src += n;
    dstva = va0 + PGSIZE;  // 处理下一页
  }
  return 0;  // 复制成功
}

/*
 * 函数功能：从用户地址空间复制数据到内核地址空间（与copyout方向相反）
 * 参数说明：
 *   pagetable：用户页表根指针
 *   dst：内核态目标地址（数据写入地址）
 *   srcva：用户态源虚拟地址（数据读取地址）
 *   len：需复制的字节数
 * 返回值：0=成功，-1=失败（如用户地址无映射）
 */
int
copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;

  while(len > 0){
    // 1. 将源虚拟地址向下对齐到页
    va0 = PGROUNDDOWN(srcva);
    // 2. 转换为物理地址（检查映射和权限）
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;

    // 3. 计算当前页可复制的字节数
    n = PGSIZE - (srcva - va0);
    if(n > len)
      n = len;

    // 4. 从用户物理地址复制n字节到内核dst
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    // 5. 更新剩余长度、内核目标地址、用户源地址
    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

/*
 * 函数功能：从用户地址空间复制以'\0'结尾的字符串到内核地址空间
 * 参数说明：
 *   pagetable：用户页表根指针
 *   dst：内核态目标地址（存储字符串）
 *   srcva：用户态源虚拟地址（字符串起始）
 *   max：最大复制字节数（防止字符串过长导致内核缓冲区溢出）
 * 返回值：0=成功（找到'\0'），-1=失败（未找到'\0'或地址无映射）
 */
int
copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;  // 标记是否找到字符串结束符'\0'

  while(got_null == 0 && max > 0){
    // 1. 源虚拟地址对齐到页，转换为物理地址
    va0 = PGROUNDDOWN(srcva);
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;

    // 2. 计算当前页可复制的字节数
    n = PGSIZE - (srcva - va0);
    if(n > max)
      n = max;

    // 3. 逐字节复制，直到找到'\0'或达到限制
    char *p = (char *) (pa0 + (srcva - va0));  // 用户物理地址的当前位置
    while(n > 0){
      if(*p == '\0'){  // 找到结束符，复制'\0'并标记
        *dst = '\0';
        got_null = 1;
        break;
      } else {  // 复制当前字符
        *dst = *p;
      }
      // 更新计数器和指针
      --n;
      --max;
      p++;
      dst++;
    }

    // 处理下一页
    srcva = va0 + PGSIZE;
  }

  // 找到'\0'返回成功，否则返回失败
  return got_null ? 0 : -1;
}


int kama_pgtblprint(pagetable_t pagetable, int depth) {
  // there are 2^9 = 512 PTEs in a page table.
  for (int i = 0; i < 512; i++) {
    pte_t pte = pagetable[i];
    if (pte & PTE_V) {                 // 如果页表项有效，按格式打印页表项
      for (int j = 0; j <=depth; ++j)
        printf(" ..");
      printf("%d: pte %p pa %p\n", i, pte, PTE2PA(pte));

      // 如果该节点不是叶节点，递归打印子节点
      if ((pte & (PTE_R | PTE_W | PTE_X)) == 0) {
        uint64 child = PTE2PA(pte);    // this PTE points to a lower-level page table.
        kama_pgtblprint((pagetable_t)child, depth + 1);
      }
    }
  }
  return 0;
}

// 打印页表
int kama_vmprint(pagetable_t pagetable) {
  printf("page table %p\n", pagetable);
  return kama_pgtblprint(pagetable, 0);
}