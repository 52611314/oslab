#ifndef LAB6_DEFS_H
#define LAB6_DEFS_H

#include "types.h"
#include "spinlock.h"
#include "kalloc.h"
#include "printf.h"

struct buf;
struct sleeplock;
struct superblock;
struct inode;
struct file;
struct stat;

void initlock(struct spinlock *, const char *);
void acquire(struct spinlock *);
void release(struct spinlock *);
int holding(struct spinlock *);
void push_off(void);
void pop_off(void);
void panic(const char *) __attribute__((noreturn));

void sleep(void *, struct spinlock *);
void wakeup(void *);
void *memset(void *, int, uint64);
void *memmove(void *, const void *, uint64);
uint64 argaddr(int);
int argint(int);

void virtio_disk_init(void);
void virtio_disk_rw(struct buf *, int);
void virtio_disk_intr(void);

void initsleeplock(struct sleeplock *, char *);
void acquiresleep(struct sleeplock *);
void releasesleep(struct sleeplock *);
int holdingsleep(struct sleeplock *);
void binit(void);
struct buf *bread(uint, uint);
void bwrite(struct buf *);
void brelse(struct buf *);
void bpin(struct buf *);
void bunpin(struct buf *);

void initlog(int, struct superblock *);
void begin_op(void);
void end_op(void);
void log_write(struct buf *);
void crash_at(int);
int crash_should_fire(int);
uint64 sys_crash_at(void);
uint64 sys_fifotest(void);

int argstr(int, char *, uint);
void fsinit(int);
void iinit(void);
struct inode *ialloc(uint, short);
void iupdate(struct inode *);
struct inode *idup(struct inode *);
void ilock(struct inode *);
void iunlock(struct inode *);
void iput(struct inode *);
void iunlockput(struct inode *);
void itrunc(struct inode *);
void stati(struct inode *, struct stat *);
int readi(struct inode *, int, uint64, uint, uint);
int writei(struct inode *, int, uint64, uint, uint);
int namecmp(const char *, const char *);
struct inode *dirlookup(struct inode *, char *, uint *);
int dirlink(struct inode *, char *, uint);
struct inode *namei(const char *);
struct inode *nameiparent(char *, char *);

void fileinit(void);
struct file *filealloc(void);
struct file *filedup(struct file *);
void fileclose(struct file *);
int filestat(struct file *, uint64);
int fileread(struct file *, uint64, int);
int filewrite(struct file *, uint64, int);

uint64 sys_dup(void);
uint64 sys_read(void);
uint64 sys_write(void);
uint64 sys_close(void);
uint64 sys_fstat(void);
uint64 sys_link(void);
uint64 sys_unlink(void);
uint64 sys_open(void);
uint64 sys_mkdir(void);
uint64 sys_mknod(void);
uint64 sys_chdir(void);

#ifdef LAB6_SELFTEST
uint bio_selftest(uint);
void log_selftest(uint);
#endif
#endif
