/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_ERRNO_H
#define RT_ERRNO_H

#define ES_E2BIG             7
#define ES_ENOEXEC           8
#define ES_ENOSYS            38
#define ES_ERESTARTSYS       (-512)
#define ES_EINVAL            22
#define ES_EINTR             4
#define ES_EAFNOSUPPORT      97
#define ES_EPIPE             32
#define ES_EPFNOSUPPORT      96
#define ES_EPROTONOSUPPORT   93
#define ES_ENOENT            2
#define ES_EAGAIN            11
#define ES_ETIMEDOUT         110
#define ES_EBADF             9
#define ES_ENOMEM            12
#define ES_ENOTSOCK          88
#define ES_EWOULDBLOCK       ES_EAGAIN
#define ES_ENOTCONN          107
#define ES_EFAULT            14
#define ES_EEXIST            17
#define ES_EACCES            13
#define ES_EDEADLK           35
#define ES_ENAMETOOLONG      36
#define ES_EPERM             1
#define ES_ESRCH             3
#define ES_EBUSY             16
#define ES_EXDEV             18
#define ES_ENOTDIR           20
#define ES_EISDIR            21
#define ES_EMFILE            24
#define ES_EROFS             30
#define ES_ERANGE            34
#define ES_ENOTEMPTY         39

#endif
