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

#include <stdarg.h>
#include <string.h>

#include "ictx.h"

/* How many of the packages to install is pkg in conflict with, whichever
   of the two says so? An Obsoletes counts whatever obsoletes says: rpm
   applies it between the packages of one transaction */
int i3_conflicts_with_marked(struct i3ctx *ictx, const struct pkg *pkg)
{
    const tn_array *pkgs = iset_packages(ictx->inset);
    int i, n = 0;

    for (i = 0; i < n_array_size(pkgs); i++) {
        const struct pkg *marked = n_array_nth(pkgs, i);

        if (pkg_conflicts_with(pkg, marked) || pkg_conflicts_with(marked, pkg))
            n++;
    }

    return n;
}

/* Is a newer version of pkg among the packages to install? */
static int newer_version_marked(struct i3ctx *ictx, const tn_array *pkgs,
                                const struct pkg *pkg)
{
    int i;

    for (i=0; i < n_array_size(pkgs); i++) {
        struct pkg *p = n_array_nth(pkgs, i);
        if (!pkg_is_kind_of(p, pkg))
            continue;

        if (pkg_cmp_evr(p, pkg) > 0 && i3_is_marked(ictx, p))
            return 1;
    }

    return 0;
}

static
int find_direct_replacement(struct i3ctx *ictx, struct pkg *pkg,
                            struct pkg **rpkg)
{
    tn_array *pkgs;
    struct pkgset *ps;
    int i;

    ps = ictx->ts->ctx->ps;
    *rpkg = NULL;

    /* simply higest version */
    if ((pkgs = pkgset_search(ps, PS_SEARCH_NAME, pkg->name))) {
        /* a marked one is the replacement, whichever version it is, even
           in conflict (the set check reports it) */
        if (newer_version_marked(ictx, pkgs, pkg)) {
            n_array_free(pkgs);
            return 1;
        }

        for (i=0; i < n_array_size(pkgs); i++) {
            struct pkg *p = n_array_nth(pkgs, i);
            if (!pkg_is_kind_of(p, pkg))
                continue;

            /* in conflict with a package to install: the one of this
               conflict, or another */
            if (i3_conflicts_with_marked(ictx, p))
                continue;

            if (pkg_cmp_evr(p, pkg) > 0) {
                *rpkg = pkg_link(p);
                break;
            }
        }
        n_array_free(pkgs);
    }

    return (*rpkg != NULL);
}

/* The depsolver's pick among the providers of req that replace installed
   dbpkg, as i3_find_req() makes it; another one leaves dbpkg in place */
static int find_replacing_provider(int indent, struct i3ctx *ictx,
                                   const struct pkg *pkg, const struct pkg *dbpkg,
                                   const struct capreq *req, struct pkg **best_pkg,
                                   tn_array *candidates)
{
    tn_array *pkgs = NULL;
    int i, found;

    *best_pkg = NULL;
    /* no pkg here: given pkg, the lookup stops with no list when pkg
       itself provides req, though another provider may replace dbpkg */
    if (!pkgset_find_match_packages(ictx->ps, NULL, req, &pkgs, 1) || pkgs == NULL)
        return 0;               /* none, or rpmlib() and other caps of no package */

    for (i = n_array_size(pkgs) - 1; i >= 0; i--) {
        if (!pkg_obsoletes_pkg(n_array_nth(pkgs, i), dbpkg))
            n_array_remove_nth(pkgs, i);
    }

    found = i3_pick_pkg(indent, ictx, pkg, pkgs, best_pkg);

    if (candidates && n_array_size(pkgs) > 1) {
        while (n_array_size(pkgs))
            n_array_push(candidates, n_array_shift(pkgs));
    }

    n_array_free(pkgs);
    return found;
}

static
int find_indirect_replacement(struct i3ctx *ictx, struct pkg *pkg,
                              struct pkg **rpkg)
{
    tn_array *pkgs;
    struct pkgset *ps;
    int i;

    ps = ictx->ts->ctx->ps;
    *rpkg = NULL;

    if ((pkgs = pkgset_search(ps, PS_SEARCH_OBSL, pkg->name))) {
        for (i=0; i < n_array_size(pkgs); i++) {
            struct pkg *p = n_array_nth(pkgs, i);

            if (!pkg_is_kind_of(p, pkg))
                continue;

            /* in conflict with a package to install: the one of this
               conflict, or another */
            if (i3_conflicts_with_marked(ictx, p))
                continue;

            if (pkg_caps_obsoletes_pkg_caps(p, pkg) &&
                pkg_cmp_name_evr(p, pkg) > 0) { /* XXX bug propably, testit */
                *rpkg = pkg_link(p);
                break;
            }
        }
        n_array_free(pkgs);
    }

    if (*rpkg && i3_is_marked(ictx, *rpkg)) {
        pkg_free(*rpkg);
        *rpkg = NULL;
        return 1;
    }

    return (*rpkg != NULL);
}

/* trying to resolve conflict by package upgrade */
static int resolve_conflict(int indent, struct i3ctx *ictx,
                            struct pkg *pkg, const struct capreq *cnfl,
                            struct pkg *dbpkg)
{
    struct capreq *req = NULL;
    struct pkg *tomark = NULL;
    struct i3pkg *i3tomark;
    tn_array   *candidates = NULL;
    int found = 0;

    i3_return_zero_if_stoppped(ictx);

    if (!ictx->ts->getop(ictx->ts, POLDEK_OP_FOLLOW))
        return 0;

    if (!capreq_versioned(cnfl))
        return 0;

    req = capreq_clone(NULL, cnfl);

#if 0                           /* debug */
    printf("B %s -> ", capreq_stra(req));
    capreq_revrel(req);
    printf("%s -> ", capreq_stra(req));
    capreq_revrel(req);
    printf("%s\n", capreq_stra(req));
#endif

    capreq_revrel(req);
    tracef(indent, "%s&%s cnfl %s\n", pkg_id(pkg), pkg_id(dbpkg), capreq_stra(cnfl));
    indent++;

    /* if newer version exists then just upgrade (UpgradeMultipleByConflict case) */
    found = find_direct_replacement(ictx, dbpkg, &tomark);
    if (!found) {
        if (i3_is_user_choosable_equiv(ictx->ts))
            candidates = pkgs_array_new(8);

        n_assert(tomark == NULL);
        found = find_replacing_provider(indent, ictx, pkg, dbpkg, req, &tomark,
                                        candidates);

        /* messy a bit, the pick chooses tomark among candidates, do pkg_link()
           here to be consistent with find_direct_replacement */
        if (tomark)
            tomark = pkg_link(tomark);

        tracef(indent, "%s&%s cnfl %s => req lookup %s\n", pkg_id(pkg), pkg_id(dbpkg),
               capreq_stra(cnfl), tomark ? pkg_id(tomark) : "null");
        capreq_revrel(req);
    }

    if (!found) {
        n_assert(tomark == NULL);
        found = find_indirect_replacement(ictx, dbpkg, &tomark);

    } else {
        struct pkg *real_tomark = tomark;

        /* tomark == NULL ? req satsfied by already installed set */
        if (tomark && candidates && n_array_size(candidates) > 1) {
            real_tomark = i3_choose_provider(ictx, pkg, req, candidates, tomark);
            n_array_cfree(&candidates);
            if (real_tomark == NULL) /* q or n */
                found = 0;
        }

        if (real_tomark != tomark) {
            pkg_free(tomark);
            if (real_tomark != NULL)
                real_tomark = pkg_link(real_tomark);
        }

        tomark = real_tomark;
    }

    if (!found)
        goto l_end;

    if (tomark == NULL)   /* already in inset, or q or n */
        goto l_end;

    /* each of the three searches above gives a package that replaces dbpkg */
    tracef(indent, "%s&%s cnfl %s => install %s\n", pkg_id(pkg), pkg_id(dbpkg),
           capreq_stra(cnfl), pkg_id(tomark));
    i3tomark = i3pkg_new(tomark, 0, pkg, req, I3PKGBY_REQ);
    i3_process_package(indent, ictx, i3tomark);
    i3pkg_free(i3tomark);

l_end:
    if (tomark)
        pkg_free(tomark);

    n_array_cfree(&candidates);
    capreq_free(req);

    return found;
}


/* a conflict with an installed package is reported once all packages are
   processed, unless dbpkg is removed by then, which alone resolves it */
struct db_conflict {
    struct pkg *pkg;
    struct pkg *dbpkg;
    char       message[0];
};

static void db_conflict_free(struct db_conflict *c)
{
    pkg_free(c->pkg);
    pkg_free(c->dbpkg);
    free(c);
}

/* resolve_conflict() may mark a replacement for dbpkg, but the
   conflict is only truly resolved if that package is installed.
   Register it for final checking after all packages are processed. */
static void register_db_conflict(struct i3ctx *ictx, struct pkg *pkg,
                                 struct pkg *dbpkg, const char *fmt, ...)
{
    struct db_conflict *c;
    char message[1024];
    va_list args;
    int i, n;

    va_start(args, fmt);
    n = n_vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    if (ictx->db_conflicts == NULL)
        ictx->db_conflicts = n_array_new(4, (tn_fn_free)db_conflict_free, NULL);

    for (i = 0; i < n_array_size(ictx->db_conflicts); i++) {
        c = n_array_nth(ictx->db_conflicts, i);
        if (c->pkg == pkg && strcmp(c->message, message) == 0)
            return;             /* pkg processed again after a rollback */
    }

    c = n_malloc(sizeof(*c) + n + 1);
    c->pkg = pkg_link(pkg);
    c->dbpkg = pkg_link(dbpkg);
    memcpy(c->message, message, n + 1);
    n_array_push(ictx->db_conflicts, c);
}

void i3_report_db_conflicts(struct i3ctx *ictx)
{
    int i;

    if (ictx->db_conflicts == NULL)
        return;

    for (i = 0; i < n_array_size(ictx->db_conflicts); i++) {
        struct db_conflict *c = n_array_nth(ictx->db_conflicts, i);

        /* pkg was rolled back, or dbpkg goes away in this transaction */
        if (!i3_is_marked(ictx, c->pkg) ||
            i3_is_marked_for_removal(ictx, c->dbpkg))
            continue;

        i3_error(ictx, c->pkg, I3ERR_DBCONFLICT, "%s", c->message);
    }

    n_array_cfree(&ictx->db_conflicts);
}

/* Does an entry of pkg name a file path? The index of capabilities, which
   i3_get_package_conflicted_pkgs() reads, does not hold its owner */
static int names_path(const struct pkg *pkg)
{
    int i;

    for (i = 0; pkg->cnfls && i < n_array_size(pkg->cnfls); i++) {
        if (capreq_is_file((struct capreq *)n_array_nth(pkg->cnfls, i)))
            return 1;
    }

    return 0;
}

/* Conflicts between the packages to install are reported once all of them
   are processed: the one a package conflicts with may get marked after it */
void i3_report_set_conflicts(struct i3ctx *ictx)
{
    const tn_array *pkgs = iset_packages(ictx->inset);
    int i, j;

    if (!ictx->ts->getop(ictx->ts, POLDEK_OP_CONFLICTS))
        return;

    for (i = 0; i < n_array_size(pkgs); i++) {
        struct pkg *pkg = n_array_nth(pkgs, i);
        tn_array *cnflpkgs;

        if (names_path(pkg)) {  /* each of them is asked instead */
            for (j = 0; j < n_array_size(pkgs); j++) {
                struct pkg *marked = n_array_nth(pkgs, j);

                if (pkg_conflicts_with(pkg, marked))
                    i3_error(ictx, pkg, I3ERR_CONFLICT, _("%s conflicts with %s"),
                             pkg_id(pkg), pkg_id(marked));
            }
            continue;
        }

        cnflpkgs = i3_get_package_conflicted_pkgs(0, ictx, pkg);
        if (cnflpkgs == NULL)
            continue;

        for (j = 0; j < n_array_size(cnflpkgs); j++) {
            struct reqpkg *cpkg = n_array_nth(cnflpkgs, j);

            if (i3_is_marked(ictx, cpkg->pkg))
                i3_error(ictx, pkg, I3ERR_CONFLICT, _("%s conflicts with %s"),
                         pkg_id(pkg), pkg_id(cpkg->pkg));
        }
        n_array_free(cnflpkgs);
    }
}

/* check if cnfl conflicts with db */
static
int find_db_conflicts_cnfl_with_db(int indent, struct i3ctx *ictx,
                                   struct pkg *pkg, const struct capreq *cnfl)
{
    int i, ncnfl = 0;
    tn_hash *ht = NULL;
    tn_array *dbpkgs = NULL;

    pkgdb_search(ictx->ts->db, &dbpkgs, PMTAG_CAP, capreq_name(cnfl),
                 iset_packages_by_recno(ictx->unset), PKG_LDWHOLE_FLDEPDIRS);

    if (dbpkgs == NULL)
        return 0;

    msgn_i(4, indent, "Processing conflict %s:%s...", pkg_id(pkg),
           capreq_stra(cnfl));
    indent++;

    if (ictx->ts->getop(ictx->ts, POLDEK_OP_ALLOWDUPS) &&
        n_array_size(dbpkgs) > 1) {

        ht = n_hash_new(21, NULL);
        n_hash_ctl(ht, TN_HASH_NOCPKEY);

        for (i=0; i<n_array_size(dbpkgs); i++) {
            struct pkg *dbpkg = n_array_nth(dbpkgs, i);
            if (n_hash_exists(ht, dbpkg->name))
                continue;

            if (!pkg_match_req(dbpkg, cnfl, 1)) {
                msgn_i(5, indent, "%s: conflict disarmed by %s",
                       capreq_stra(cnfl), pkg_id(dbpkg));
                n_hash_insert(ht, dbpkg->name, pkg);
            }
        }
    }

    for (i=0; i < n_array_size(dbpkgs); i++) {
        struct pkg *dbpkg = n_array_nth(dbpkgs, i);

        msg_i(6, indent, "%d. %s (%s) <-> %s ?\n", i, pkg_id(pkg),
              capreq_stra(cnfl), pkg_id(dbpkg));

        if (ht && n_hash_exists(ht, dbpkg->name))
            continue;

        if (!pkg_is_colored_like(pkg, dbpkg))
            continue;

        if (pkg_match_req(dbpkg, cnfl, 1)) {
            /* may mark a package that replaces dbpkg, see register_db_conflict */
            resolve_conflict(indent, ictx, pkg, cnfl, dbpkg);
            register_db_conflict(ictx, pkg, dbpkg,
                                 _("%s (cnfl %s) conflicts with installed %s"),
                                 pkg_id(pkg), capreq_stra(cnfl), pkg_id(dbpkg));
            ncnfl++;
        }
    }

    if (ht)
        n_hash_free(ht);

    n_array_free(dbpkgs);

    return ncnfl;
}

/* check if db conflicts with cap */
static
int find_db_conflicts_dbcnfl_with_cap(int indent, struct i3ctx *ictx,
                                      struct pkg *pkg, const struct capreq *cap)
{
    int i, j, ncnfl = 0, by_obsl;
    tn_array *dbpkgs = NULL;

    pkgdb_search(ictx->ts->db, &dbpkgs, PMTAG_CNFL, capreq_name(cap),
                 iset_packages_by_recno(ictx->unset), PKG_LDWHOLE_FLDEPDIRS);

    /* Obsoletes have an index of their own; obsoletes = no skips them, as
       it does for Obsoletes of a new package */
    by_obsl = ictx->ts->getop(ictx->ts, POLDEK_OP_OBSOLETES);
/* see pkg.c for the OBSOLETES_MATCH_PROVIDES rationale */
#ifndef OBSOLETES_MATCH_PROVIDES
    /* Obsoletes name a package, never one of its Provides */
    by_obsl = by_obsl && pkg_eq_capreq(pkg, cap);
#endif
    if (by_obsl)
        pkgdb_search(ictx->ts->db, &dbpkgs, PMTAG_OBSL, capreq_name(cap),
                     iset_packages_by_recno(ictx->unset), PKG_LDWHOLE_FLDEPDIRS);

    if (dbpkgs == NULL)
        return 0;

    for (i = 0; i < n_array_size(dbpkgs); i++) {
        struct pkg *dbpkg = n_array_nth(dbpkgs, i);

        msg(6, "%s (%s) <-> %s ?\n", pkg_id(pkg),
            capreq_stra(cap), pkg_id(dbpkg));

        for (j = 0; j < n_array_size(dbpkg->cnfls); j++) {
            struct capreq *cnfl = n_array_nth(dbpkg->cnfls, j);

            if (capreq_is_obsl(cnfl) && !by_obsl)
                continue;

            if (cap_match_req(cap, cnfl, 1)) {
                /* may mark a package that replaces dbpkg, see register_db_conflict */
                resolve_conflict(indent, ictx, pkg, cnfl, dbpkg);
                if (capreq_is_obsl(cnfl))
                    register_db_conflict(ictx, pkg, dbpkg,
                                         _("%s is obsoleted by installed %s (%s)"),
                                         pkg_id(pkg), pkg_id(dbpkg), capreq_stra(cnfl));
                else
                    register_db_conflict(ictx, pkg, dbpkg,
                                         _("%s (cap %s) conflicts with installed %s (%s)"),
                                         pkg_id(pkg), capreq_stra(cap),
                                         pkg_id(dbpkg), capreq_stra(cnfl));
                ncnfl++;
            }
        }
    }

    n_array_free(dbpkgs);
    return ncnfl;
}

tn_array *i3_get_package_conflicted_pkgs(int indent, struct i3ctx *ictx, const struct pkg *pkg) {
    if (pkg->cnfls == NULL) {
        return NULL;
    }

    return pkgset_get_conflicted_packages(indent, ictx->ps, pkg);
}

int i3_process_pkg_conflicts(int indent, struct i3ctx *ictx, struct i3pkg *i3pkg)
{
    struct pkg *pkg = i3pkg->pkg;
    int i, n, ncnfl = 0;

    i3_return_zero_if_stoppped(ictx);

    if (!ictx->ts->getop(ictx->ts, POLDEK_OP_CONFLICTS))
        return 1;

    tracef(indent, "%s", pkg_id(pkg));

    /*
       XXX selfcaps are added on index, but here they may be not indexed at all here.
    */
    pkg_add_selfcap(pkg);

    /* conflicts with db packages */
    for (i = 0; i < n_array_size(pkg->caps); i++) {
        struct capreq *cap = n_array_nth(pkg->caps, i);

        if (ictx->ts->getop(ictx->ts, POLDEK_OP_VRFYMERCY) && capreq_is_bastard(cap))
            continue;

        msg_i(3, indent, "cap %s\n", capreq_stra(cap));
        n = find_db_conflicts_dbcnfl_with_cap(indent, ictx, pkg, cap);
        ncnfl += n;
    }


    if (pkg->cnfls != NULL) {
        for (i = 0; i < n_array_size(pkg->cnfls); i++) {
            struct capreq *cnfl = n_array_nth(pkg->cnfls, i);

            if (capreq_is_obsl(cnfl))
                continue;

            msg_i(3, indent, "cnfl %s\n", capreq_stra(cnfl));

            n = find_db_conflicts_cnfl_with_db(indent, ictx, pkg, cnfl);
            ncnfl += n;
        }

    }

    /* XXX: find file-based conflicts should be here, but it is too slow;
       rpmlib checks conflicts in special way and it is not available via API */

    return ncnfl == 0;
}
