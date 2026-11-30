/*
  Copyright (C) 2000 - 2008 Pawel A. Gajda <mis@pld-linux.org>

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License, version 2 as
  published by the Free Software Foundation (see file COPYING for details).

  You should have received a copy of the GNU General Public License along
  with this program; if not, write to the Free Software Foundation, Inc.,
  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <netinet/in.h>
#include <sys/types.h>
#include <sys/stat.h>

#include <trurl/nstr.h>
#include <trurl/nassert.h>

#include "compiler.h"
#include "i18n.h"
#include "log.h"
#include "capreq.h"
#include "pkg.h"
#include "pkgfl.h"

/* caps, mean selfcap + caps + owned files iterator */
struct pkg_cap_iter {
    const struct pkg *pkg;
    struct capreq    *cap;      /* made here: the selfcap or a file */
    unsigned         flags;
    int              ncap;      /* -1: the selfcap is next */
    struct pkgfl_it  fit;
    int              fit_initialized;
};


/* caps do not hold it, unless pkg_add_selfcap() put it there */
static int iter_makes_selfcap(const struct pkg_cap_iter *it)
{
    return (it->pkg->flags & PKG_HAS_SELFCAP) == 0;
}

static struct capreq *new_selfcap(const struct pkg *pkg)
{
    return capreq_new(NULL, pkg->name, pkg->epoch, pkg->ver, pkg->rel,
                      REL_EQ, 0);
}

struct pkg_cap_iter *pkg_cap_iter_new_ex(const struct pkg *pkg, unsigned flags)
{
    struct pkg_cap_iter *it = n_calloc(sizeof(*it), 1);
    it->pkg = pkg;
    it->flags = flags;
    it->ncap = -1;
    it->cap = NULL;
    it->fit_initialized = 0;
    return it;
}

struct pkg_cap_iter *pkg_cap_iter_new(const struct pkg *pkg)
{
    return pkg_cap_iter_new_ex(pkg, 0);
}

void pkg_cap_iter_free(struct pkg_cap_iter *it)
{
    if (it->cap)
        capreq_free(it->cap);
    memset(it, 0, sizeof(*it));
    n_free(it);
}

const struct capreq *pkg_cap_iter_get(struct pkg_cap_iter *it)
{
    const struct pkg *pkg = it->pkg;
    struct capreq *cap;
    const char *path;
    struct flfile *flfile = NULL;

    if (it->cap) {
        capreq_free(it->cap);
        it->cap = NULL;
    }

    if (it->ncap < 0) {
        it->ncap = 0;
        if (iter_makes_selfcap(it)) {
            it->cap = new_selfcap(pkg);
            if (it->cap)
                return it->cap;
        }
    }

    if (pkg->caps && it->ncap < n_array_size(pkg->caps)) {
        cap = n_array_nth(pkg->caps, it->ncap);
        it->ncap++;
        return cap;
    }

    if (pkg->fl == NULL || (it->flags & PKG_CAP_ITER_NOFL))
        return NULL;

    if (!it->fit_initialized) {
        pkgfl_it_init(&it->fit, it->pkg->fl);
        it->fit_initialized = 1;
    }

    path = pkgfl_it_get(&it->fit, &flfile);
    if (path) {
        unsigned flags = CAPREQ_BASTARD;
        if (S_ISDIR(flfile->mode))
            flags |= CAPREQ_ISDIR;

        it->cap = capreq_new(NULL, path, 0, NULL, NULL, 0, flags);
    }
    return it->cap;
}


int pkg_cap_iter_size(const struct pkg_cap_iter *it)
{
    int n = it->pkg->caps ? n_array_size(it->pkg->caps) : 0;

    n_assert(it->flags & PKG_CAP_ITER_NOFL); /* files are not counted */
    return iter_makes_selfcap(it) ? n + 1 : n;
}

const struct capreq *pkg_cap_iter_nth(struct pkg_cap_iter *it, int i)
{
    n_assert(it->flags & PKG_CAP_ITER_NOFL);
    n_assert(i >= 0);

    if (it->cap) {
        capreq_free(it->cap);
        it->cap = NULL;
    }

    if (iter_makes_selfcap(it)) {
        if (i == 0) {
            it->cap = new_selfcap(it->pkg);
            return it->cap;
        }
        i--;
    }

    if (it->pkg->caps == NULL || i >= n_array_size(it->pkg->caps))
        return NULL;

    return n_array_nth(it->pkg->caps, i);
}


/* requirements iterator */
struct pkg_req_iter {
    const struct pkg *pkg;
    unsigned         flags;
    unsigned         current_req_type;

    int              nreq;
    int              nsug;

    tn_array         *requiredirs;
    struct capreq    *req;
    int              ndir;
};

struct pkg_req_iter *pkg_req_iter_new(const struct pkg *pkg, unsigned flags)
{
    struct pkg_req_iter *it = n_calloc(sizeof(*it), 1);
    it->pkg = pkg;

    if (flags == 0)
        flags = PKG_ITER_REQIN;
    it->current_req_type = 0;

    it->flags = flags;
    it->req = NULL;
    it->requiredirs = NULL;
    return it;
}

void pkg_req_iter_free(struct pkg_req_iter *it)
{
    if (it->req)
        capreq_free(it->req);
    n_array_cfree(&it->requiredirs);
    memset(it, 0, sizeof(*it));
    n_free(it);
}

const struct capreq *pkg_req_iter_get(struct pkg_req_iter *it)
{
    struct capreq *req;

    it->current_req_type = 0;   /* reset type */

    if (it->pkg->reqs && it->nreq < n_array_size(it->pkg->reqs)) {
        req = n_array_nth(it->pkg->reqs, it->nreq);
        it->nreq++;

        if ((it->flags & PKG_ITER_REQUN) && !capreq_is_prereq_un(req))
            return pkg_req_iter_get(it);

        else if ((it->flags & PKG_ITER_REQUN) == 0 && !capreq_is_prereq(req) && capreq_is_prereq_un(req))
            return pkg_req_iter_get(it);

        /* set type of returned (current) req */
        if (capreq_is_prereq_un(req))
            it->current_req_type = PKG_ITER_REQUN;
        else
            it->current_req_type = PKG_ITER_REQIN;

        return req;
    }

    if ((it->flags & PKG_ITER_REQSUG)) {
        if (it->pkg->sugs && it->nsug < n_array_size(it->pkg->sugs)) {
            req = n_array_nth(it->pkg->sugs, it->nsug);
            it->current_req_type = PKG_ITER_REQSUG;
            it->nsug++;

            return req;
        }
    }

    if ((it->flags & PKG_ITER_REQDIR) == 0) /* without required directories */
        return NULL;

    /* already got dirs in pkg->reqs */
    if (it->pkg->flags & PKG_INCLUDED_DIRREQS)
        return NULL;

    if (it->req) {
        capreq_free(it->req);
        it->req = NULL;
    }

    if (it->requiredirs == NULL) {
        it->requiredirs = pkg_required_dirs(it->pkg);
        if (it->requiredirs == NULL)
            return NULL;
        it->ndir = 0;
    }

    if (it->ndir < n_array_size(it->requiredirs)) {
        const char *path = n_array_nth(it->requiredirs, it->ndir);
        char tmp[PATH_MAX];
        const char *rname = tmp;

        if (*path == '/')
            rname = path;
        else
            n_snprintf(tmp, sizeof(tmp), "/%s", path);


        it->ndir++;
        DBGF("%s %s\n", pkg_id(it->pkg), rname);

        it->req = capreq_new(NULL, rname, 0, NULL, NULL, 0,
                             CAPREQ_BASTARD | CAPREQ_ISDIR);
        it->current_req_type = PKG_ITER_REQIN;/* autodirdeps are always REQIN */
        return it->req;
    }

    return NULL;
}

unsigned pkg_req_iter_current_req_type(const struct pkg_req_iter *it)
{
    n_assert(it->current_req_type > 0);
    return it->current_req_type;
}
