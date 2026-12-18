/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#ifndef COMMON__UV_ERRNO_H
#define COMMON__UV_ERRNO_H

#include "common/errno.h"

#include "uv.h"

static inline errno_t uv_errno_to_posix_errno(int uv_errno)
{
	switch (uv_errno) {
	case UV_E2BIG:
		return E2BIG;
	case UV_EACCES:
		return EACCES;
	case UV_EADDRINUSE:
		return EADDRINUSE;
	case UV_EADDRNOTAVAIL:
		return EADDRNOTAVAIL;
	case UV_EAFNOSUPPORT:
		return EAFNOSUPPORT;
	case UV_EAGAIN:
		return EAGAIN;
	case UV_EAI_ADDRFAMILY:
		return EOPNOTSUPP;
	case UV_EAI_AGAIN:
		return EAGAIN;
	case UV_EAI_BADHINTS:
		return EOPNOTSUPP;
	case UV_EAI_CANCELED:
		return ECANCELED;
	case UV_EAI_FAIL:
		return EPIPE;
	case UV_EAI_FAMILY:
		return EOPNOTSUPP;
	case UV_EAI_MEMORY:
		return ENOMEM;
	case UV_EALREADY:
		return EALREADY;
	case UV_EBADF:
		return EBADF;
	case UV_EBUSY:
		return EBUSY;
	case UV_ECANCELED:
		return ECANCELED;
	case UV_ECHARSET:
		return EINVAL;
	case UV_ECONNABORTED:
		return ECONNABORTED;
	case UV_ECONNREFUSED:
		return ECONNREFUSED;
	case UV_ECONNRESET:
		return ECONNRESET;
	case UV_EDESTADDRREQ:
		return EDESTADDRREQ;
	case UV_EEXIST:
		return EEXIST;
	case UV_EFAULT:
		return EFAULT;
	case UV_EFBIG:
		return EFBIG;
	case UV_EHOSTUNREACH:
		return EHOSTUNREACH;
	case UV_EINTR:
		return EINTR;
	case UV_EINVAL:
		return EINVAL;
	case UV_EIO:
		return EIO;
	case UV_EISCONN:
		return EISCONN;
	case UV_EISDIR:
		return EISDIR;
	case UV_ELOOP:
		return ELOOP;
	case UV_EMFILE:
		return EMFILE;
	case UV_EMSGSIZE:
		return EMSGSIZE;
	case UV_ENAMETOOLONG:
		return ENAMETOOLONG;
	case UV_ENETDOWN:
		return ENETDOWN;
	case UV_ENETUNREACH:
		return ENETUNREACH;
	case UV_ENFILE:
		return ENFILE;
	case UV_ENOBUFS:
		return ENOBUFS;
	case UV_ENODEV:
		return ENODEV;
	case UV_ENOENT:
		return ENOENT;
	case UV_ENOMEM:
		return ENOMEM;
	case UV_ENONET:
		return EPIPE;
	case UV_ENOPROTOOPT:
		return ENOPROTOOPT;
	case UV_ENOSPC:
		return ENOSPC;
	case UV_ENOSYS:
		return ENOSYS;
	case UV_ENOTCONN:
		return ENOTCONN;
	case UV_ENOTDIR:
		return ENOTDIR;
	case UV_ENOTEMPTY:
		return ENOTEMPTY;
	case UV_ENOTSOCK:
		return ENOTSOCK;
	case UV_ENOTSUP:
		return ENOTSUP;
	case UV_EOVERFLOW:
		return EOVERFLOW;
	case UV_EPERM:
		return EPERM;
	case UV_EPIPE:
		return EPIPE;
	case UV_EPROTO:
		return EPROTO;
	case UV_EPROTONOSUPPORT:
		return EPROTONOSUPPORT;
	case UV_EPROTOTYPE:
		return EPROTOTYPE;
	case UV_ERANGE:
		return ERANGE;
	case UV_EROFS:
		return EROFS;
	case UV_ESHUTDOWN:
		return EPIPE;
	case UV_ESPIPE:
		return ESPIPE;
	case UV_ESRCH:
		return ESRCH;
	case UV_ETIMEDOUT:
		return ETIMEDOUT;
	case UV_ETXTBSY:
		return ETXTBSY;
	case UV_EXDEV:
		return EXDEV;
	case UV_EOF:
		return ENOSPC;
	case UV_ENXIO:
		return ENXIO;
	case UV_EMLINK:
		return EMLINK;
	case UV_ENOTTY:
		return ENOTTY;
	case UV_EILSEQ:
		return EILSEQ;
	case UV_ESOCKTNOSUPPORT:
		return EPROTONOSUPPORT;
	case UV_ENODATA:
		return ENODATA;
	case UV_ENOEXEC:
		return ENOEXEC;
	default:
		return EINVAL;
	}
}

#endif
