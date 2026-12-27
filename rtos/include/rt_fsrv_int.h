/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_FSRV_INT_H
#define RT_FSRV_INT_H

#define SRV_OCB_MAX 16u
#define RT_RAMFS_DIR_TAG 0x100u

struct srv_ocb {
    u32 used;
    u32 refcnt;
    u32 node;
    u32 off;
};

int rt_srv_ocb_alloc(u32 node);
struct srv_ocb *rt_srv_ocb_get(int id);
int rt_srv_ocb_ref(int id);
int rt_srv_ocb_release(int id);
bool rt_srv_ocb_in_use(u32 node);

u64 rt_dir_epoch(void);
int rt_dir_path(struct rt_proc *p, struct rt_open_file *file, char *out);
int rt_cwd_set(struct rt_proc *p, const char *path, u64 epoch);

void rt_srv_tty(void *arg);
void rt_srv_ramfs(void *arg);
u32 rt_ramfs_node_count(void);
int rt_ramfs_is_core_path(const char *path);

#endif /* RT_FSRV_INT_H */
