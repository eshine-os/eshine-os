/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_FS_H
#define RT_FS_H

/* Fragment of rtos.h, included in place; not self-contained. */

int  rt_fd_open(struct rt_proc *p, const char *kpath);
int  rt_fd_open_flags(struct rt_proc *p, const char *kpath, u32 flags,
                      bool *is_dir_out);
int  rt_fd_create_flags(struct rt_proc *p, const char *kpath, u32 flags,
                        bool strict_parent);
int  rt_fd_close(struct rt_proc *p, int fd);
long rt_fd_seek(struct rt_proc *p, int fd, u32 off);
long rt_fd_read(struct rt_proc *p, int fd, char *kbuf, u32 len);
long rt_fd_write(struct rt_proc *p, int fd, const char *kbuf, u32 len);
void rt_cwd_init(struct rt_proc *p, struct rt_proc *parent);
void rt_fd_fork(struct rt_proc *pp, struct rt_proc *cp);
void rt_fd_close_all(struct rt_proc *p);
long rt_fd_poll(struct rt_proc *p, int fd);
long rt_fd_getdents64(struct rt_proc *p, int fd, char *ubuf, u32 len);
long rt_fd_fstatat(struct rt_proc *p, const char *kpath, u32 *mode, u32 *size);
long rt_fd_fstat(struct rt_proc *p, int fd, u32 *mode, u32 *size,
                 char *path_out, u32 path_cap);
long rt_fd_truncate(struct rt_proc *p, int fd, u32 length);
long rt_fd_mkdir(struct rt_proc *p, const char *kpath);
long rt_fd_unlink_flags(struct rt_proc *p, const char *kpath, u32 flags);
long rt_fd_rename(struct rt_proc *p, const char *oldpath,
                  const char *newpath, u32 flags);
long rt_fd_dup3(struct rt_proc *p, int oldfd, int newfd, u64 flags);
long rt_proc_child_alive(struct rt_proc *p, int pid);
void rt_srv_boot(rt_task_t *shell);
/* FD table operations shared by the file, socket, and pipe clients. */
void fd_zero(void *dst, u32 n);
void rt_fdreq_init(struct rt_fdreq *req, u32 op, u32 ocb, const char *path);
typedef void (*rt_fd_handler)(int, struct rt_recvinfo, struct rt_fdreq);
void rt_fdsrv_run(const char *path, rt_fd_handler handle, u64 timeout,
                  void (*idle)(void));

int rt_fd_reserve(struct rt_proc *p, struct rt_open_file **file);
void rt_fd_publish(struct rt_proc *p, int fd, struct rt_open_file *file);
void rt_fd_cancel(struct rt_proc *p, int fd, struct rt_open_file *file);
struct rt_open_file *rt_fd_get(struct rt_proc *p, int fd, struct rt_fd *snapshot);
struct rt_open_file *rt_fd_get_stdio(struct rt_proc *p, int fd, bool *console);
void rt_fd_put(struct rt_open_file *file);
void rt_open_file_get(struct rt_open_file *file);
void rt_open_file_put(struct rt_open_file *file);
void rt_open_file_closed(struct rt_open_file *file, long status);
void rt_fd_abandon_task(rt_task_t *task);
void rt_fd_close_exec(struct rt_proc *p);
long rt_fd_cloexec(struct rt_proc *p, int fd, long op, u64 flags);
void rt_fd_lower_limit(struct rt_proc *p, u32 limit);
int rt_fd_reserve_pair(struct rt_proc *p, int fd[2],
                       struct rt_open_file *files[2]);
void rt_fd_publish_pair(struct rt_proc *p, const int fd[2],
                        struct rt_open_file *const files[2]);
struct rt_udp_addr {
    u16 family;
    u8 port[2];
    u8 ip[4];
    u8 pad[8];
};
struct rt_udp_packet {
    struct rt_udp_addr addr;
    char data[RT_FD_DATA];
};
#define RT_SOCK_PATH 24u             /* AF_UNIX path including NUL */
int  rt_fd_socket(struct rt_proc *p, int udp);
static inline bool rt_fd_is_udp(const struct rt_open_file *file)
{
    return file->kind == RT_FILE_UDP;
}
long rt_fd_udp(struct rt_open_file *file, struct rt_fdreq *req,
               struct rt_udp_packet *reply);
long rt_fd_read_file(struct rt_open_file *file, char *kbuf, u32 len);
long rt_fd_write_file(struct rt_open_file *file, const char *kbuf, u32 len);
long rt_fd_ramfs_mmap_page(struct rt_proc *p, int fd, u32 file_off,
                           u64 dst_pa, bool check_eof);
long rt_fd_bind_file(struct rt_open_file *file, const char *path);
long rt_udp_request(const struct rt_fdreq *req, struct rt_udp_packet *reply);
long rt_fd_listen(struct rt_proc *p, int fd, long backlog);
int  rt_fd_accept(struct rt_proc *p, int fd);
long rt_fd_connect(struct rt_proc *p, int fd, const char *upath);
long rt_fd_shutdown(struct rt_proc *p, int fd, long how);
void rt_sock_boot(void);

#endif /* RT_FS_H */
