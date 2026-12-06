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

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

#include <trurl/trurl.h>

#include "compiler.h"
#include "i18n.h"
#include "log.h"
#include "booldep.h"
#include "capreq.h"
#include "capreqidx.h"
#include "pkg.h"
#include "pkgset.h"

static int process_boolreq(int indent, tn_array *reqpkgs, struct pkgset *ps,
                           const struct pkg *pkg, struct capreq *req, bool strict);

void *pkg_na_malloc(const struct pkg *pkg, size_t size);

static struct pkg_unreq *pkg_unreq_new(struct capreq *req, int mismatch)
{
    struct pkg_unreq *unreq;
    char s[512];
    int n;

    n = capreq_snprintf(s, sizeof(s), req);

    unreq = n_malloc(sizeof(*unreq) + n + 1);
    unreq->mismatch = mismatch;
    memcpy(unreq->req, s, n + 1);
    return unreq;
}

static int add_unreq(tn_hash *unreqh, const struct pkg *pkg, struct capreq *req, int mismatch)
{
    tn_array *unreqs;
    const char *id = pkg_id(pkg);

    if ((unreqs = n_hash_get(unreqh, id)) == NULL) {
        unreqs = n_array_new(2, free, NULL);
        n_hash_insert(unreqh, id, unreqs);
    }

    n_array_push(unreqs, pkg_unreq_new(req, mismatch));
    return 1;
}


static
struct reqpkg *reqpkg_new(struct pkg *pkg, struct capreq *req, uint8_t flags, int nadds)
{
    struct reqpkg *rpkg;

    if (flags & REQPKG_MULTI) {
        n_assert(nadds > 0);
        rpkg = pkg_na_malloc(pkg, sizeof(*rpkg) + ((nadds + 1) * sizeof(rpkg)));
        rpkg->adds[nadds] = NULL;

    } else {
        rpkg = pkg_na_malloc(pkg, sizeof(*rpkg) + (nadds * sizeof(rpkg)));
    }

    rpkg->pkg = pkg;
    rpkg->req = req;
    rpkg->flags = flags;
    return rpkg;
}

static int reqpkg_cmp(struct reqpkg *p1, struct reqpkg *p2)
{
    return pkg_cmp_id(p1->pkg, p2->pkg);
}

static tn_array *reqpkgs_array_new(int size)
{
    tn_array *re = n_array_new(size, NULL, (tn_fn_cmp)reqpkg_cmp);
    n_array_ctl(re, TN_ARRAY_AUTOSORTED);

    return re;
}

static
int add_reqpkg(tn_array *reqpkgs, struct capreq *req, struct pkg *pkg)
{
    struct reqpkg tmp = { NULL, NULL, 0 };
    struct reqpkg *rpkg;

    tmp.pkg = pkg;

    rpkg = n_array_bsearch(reqpkgs, &tmp);
    if (rpkg == NULL) {
        rpkg = reqpkg_new(pkg, req, 0, 0);
        n_array_push(reqpkgs, rpkg);

        //n_array_isort(di->reqpkgs);
        //if (pkg->revreqpkgs == NULL)
        //    pkg->revreqpkgs = n_array_new(2, NULL, (tn_fn_cmp)pkg_cmp_id);
        //n_array_push(dpkg->revreqpkgs, pkg);
    }

    if (capreq_is_prereq(req))
        rpkg->flags |= REQPKG_PREREQ;

    if (capreq_is_prereq_un(req))
        rpkg->flags |= REQPKG_PREREQ_UN;

    return 1;
}

static
int process_req(tn_array *reqpkgs, struct capreq *req, tn_array *matches)
{
    uint8_t flags;
    struct reqpkg *rpkg;
    struct reqpkg tmp_rpkg = {NULL, NULL, 0};

    n_assert(matches);

    if (n_array_size(matches) == 0)          /* selfmatched */
        return 1;

    if (n_array_size(matches) == 1)
        return add_reqpkg(reqpkgs, req, n_array_nth(matches, 0));

    flags = 0;
    flags |= capreq_is_prereq(req) ? REQPKG_PREREQ : 0;
    flags |= capreq_is_prereq_un(req) ? REQPKG_PREREQ_UN : 0;

    tmp_rpkg.pkg = n_array_nth(matches, 0);
    rpkg = n_array_bsearch(reqpkgs, &tmp_rpkg);

    int isneq = 1;
    /* compare the list */
    if (rpkg != NULL && rpkg->flags & REQPKG_MULTI) {
        int i = 0;
        isneq = 0;
        while (rpkg->adds[i] != NULL) {
            if (i+1 >= n_array_size(matches)) {   /* different length */
                isneq = 1;
                break;
            }

            if (rpkg->adds[i]->pkg != n_array_nth(matches, i + 1)) {
                isneq = 1;
                break;
            }
            i++;
        }
    }

    if (isneq) {
        struct pkg *pkg;

        pkg = n_array_nth(matches, 0);
        rpkg = reqpkg_new(pkg, req, flags | REQPKG_MULTI, n_array_size(matches) - 1);
        n_array_push(reqpkgs, rpkg);

        for (int i=1; i < n_array_size(matches); i++) {
            pkg = n_array_nth(matches, i);
            rpkg->adds[i - 1] = reqpkg_new(pkg, req, flags, 0);
        }
    }

    return 1;
}

static bool has_package(const tn_array *pkgs, const struct pkg *pkg)
{
    for (int i=0; i < n_array_size(pkgs); i++)
        if (n_array_nth(pkgs, i) == pkg)
            return true;

    return false;
}

static
int process_reqs(int indent, tn_array *reqpkgs, struct pkgset *ps, const struct pkg *pkg,
                 tn_hash *cache, bool strict, tn_hash *unreqh)
{
    int nerrors = 0;

    msgn_i(4, indent, "pkg %s", pkg_id(pkg));
    indent++;

    if (pkg->reqs == NULL)
        return 0;

    for (int i=0; i < n_array_size(pkg->reqs); i++) {
        struct capreq *req = n_array_nth(pkg->reqs, i);
        if (capreq_is_rpmlib(req))
            continue;

        if (booldep_is_boolean_req(req)) {
            if (!process_boolreq(indent, reqpkgs, ps, pkg, req, strict)) {
                nerrors++;
                if (unreqh)
                    add_unreq(unreqh, pkg, req, false);
            }
            continue;
        }

        tn_array *matches = NULL;
        char key[512];
        uint32_t khash;
        int klen;

        klen = capreq_snprintf(key, sizeof(key), req);
        n_assert(klen > 0);
        const char *streq = key;

        //klen = n_snprintf(key, sizeof(key), "%s:%s", pkg_id(pkg), capreq_stra(req));
        khash = n_hash_compute_hash(cache, key, klen);
        if (n_hash_hexists(cache, streq, klen, khash)) {
            matches = n_hash_hget(cache, streq, klen, khash);

        } else {
            /* shared by all requirers: all providers, the requirer among
               them is checked below */
            int found = pkgset_find_match_packages(ps, NULL, req, &matches, strict);
            if (found && matches == NULL)
                matches = pkgs_array_new(2);

            n_hash_hinsert(cache, streq, klen, khash, matches);
        }

        if (matches == NULL) { /* not found / unmatched */
            goto l_err_notfound;
        }

        if (n_array_size(matches) == 0 || has_package(matches, pkg)) { /* selfmatches */
            msgn_i(4, indent, _(" req %-35s --> self/ internal"), streq);
            continue;

        } else {
            msg_i(4, indent, " req %-35s --> ", streq);
            for (int ii=0; ii < n_array_size(matches); ii++)
                msg_i(4, indent, "_%s, ", pkg_id(n_array_nth(matches, ii)));
            msg_i(4, indent, "_\n");
        }

        if (process_req(reqpkgs, req, matches))
            continue;

        goto l_err_match;   /* found but not fit */

    l_err_notfound:
        nerrors++;
        if (unreqh)
            add_unreq(unreqh, pkg, req, false);
        continue;

    l_err_match:
        nerrors++;
        if (unreqh)
            add_unreq(unreqh, pkg, req, true);
    }

    return nerrors;
}

struct bool_ctx {
    struct pkgset    *ps;
    const struct pkg *pkg;
    bool             strict;
};

/* booldep_eval() cost: the whole set counts as present, 0 if pkg or another
   package of it provides req, -1 if none does */
static int bool_req_cost(const struct capreq *req, tn_array **providers,
                         void *ptr)
{
    struct bool_ctx *bc = ptr;

    if (!pkgset_find_match_packages(bc->ps, bc->pkg, req, NULL, bc->strict))
        return -1;

    if (providers)              /* with/without intersect the providers */
        *providers = pkgset_find_providers(bc->ps, req, bc->strict);

    return 0;
}

/* if/unless hold depending on what gets installed, and the owners of a path
   left out of a pndir file list can't be seen: neither can be decided */
static int is_undecidable(const struct pkgset *ps, const struct booldep *dep)
{
    return booldep_is_conditional(dep) || pkgset_booldep_path_unlisted(ps, dep);
}

static int pkgs_has(const tn_array *pkgs, const struct pkg *pkg)
{
    for (int i = 0; i < n_array_size(pkgs); i++)
        if (n_array_nth(pkgs, i) == pkg)
            return 1;

    return 0;
}

/* Adds the packages a boolean requirement comes down to; 0 if it can't be
   satisfied in the set or decided. */
static int process_boolreq(int indent, tn_array *reqpkgs, struct pkgset *ps,
                           const struct pkg *pkg, struct capreq *req, bool strict)
{
    struct bool_ctx bc = { ps, pkg, strict };
    struct booldep_eval_ctx ectx = { &bc, bool_req_cost, NULL };
    struct booldep *dep;
    tn_array *conjs = NULL;
    int ok = 1;

    if ((dep = booldep_parse_capreq(req)) == NULL)
        return 0;

    if (is_undecidable(ps, dep))
        msgn_i(4, indent, " req %-35s --> undecidable", capreq_stra(req));
    else
        conjs = booldep_eval_providers(dep, &ectx);

    booldep_free(dep);

    if (conjs == NULL)
        return 0;

    msgn_i(4, indent, " req %-35s --> %d conjunct(s)",
           capreq_stra(req), n_array_size(conjs));

    for (int i = 0; ok && i < n_array_size(conjs); i++) {
        tn_array *pkgs = n_array_nth(conjs, i);

        /* met with no package, or by pkg itself */
        if (n_array_size(pkgs) == 0 || pkgs_has(pkgs, pkg))
            continue;

        n_array_sort(pkgs);
        /* stores req: its Requires(pre) puts the provider first */
        ok = process_req(reqpkgs, req, pkgs);
    }

    n_array_free(conjs);
    return ok;
}

tn_array *pkgset_get_required_packages_x(int indent, struct pkgset *ps,
                                         const struct pkg *pkg, tn_hash **unreqh)
{
    if (pkg->reqs == NULL) {
        return NULL;
    }

    if (ps->_req_cache == NULL) {
        ps->_req_cache = n_hash_new(n_array_size(ps->pkgs), (tn_fn_free)n_array_free);
        n_hash_ctl(ps->_req_cache, TN_HASH_REHASH);
    }

    if (unreqh && *unreqh == NULL) {
        *unreqh = n_hash_new(128, (tn_fn_free)n_array_free);
        n_hash_ctl(*unreqh, TN_HASH_REHASH);
    }

    pkgset__index_caps(ps);

    tn_array *reqpkgs = reqpkgs_array_new(n_array_size(pkg->reqs)/2+2);
    process_reqs(indent, reqpkgs, ps, pkg, ps->_req_cache, true,
                 unreqh ? *unreqh : NULL);

    if (n_array_size(reqpkgs) == 0) {
        n_array_cfree(&reqpkgs);
    }

    return reqpkgs;
}

tn_array *pkgset_get_required_packages(int indent, struct pkgset *ps,
                                       const struct pkg *pkg)
{
    tn_array *reqpkgs = NULL;

    if (ps->_reqpkgs_cache == NULL) {
        ps->_reqpkgs_cache = n_hash_new(n_array_size(ps->pkgs), (tn_fn_free)n_array_free);
        n_hash_ctl(ps->_reqpkgs_cache, TN_HASH_REHASH);
    } else {
        reqpkgs = n_hash_get(ps->_reqpkgs_cache, pkg_id(pkg));
        if (reqpkgs)
            return n_ref(reqpkgs);
    }

    reqpkgs = pkgset_get_required_packages_x(indent, ps, pkg, NULL);

    if (reqpkgs)
        n_hash_insert(ps->_reqpkgs_cache, pkg_id(pkg), n_ref(reqpkgs));

    return reqpkgs;
}

static int cnfl_matches_pkg(struct capreq *cnfl, const struct pkg *spkg)
{
/* see pkg.c for the OBSOLETES_MATCH_PROVIDES rationale */
#ifndef OBSOLETES_MATCH_PROVIDES
    if (capreq_is_obsl(cnfl)) {
        /* as in rpm: a package name and its EVR, never Provides */
        return strcmp(spkg->name, capreq_name(cnfl)) == 0 &&
               pkg_evr_match_req(spkg, cnfl, 0);
    }
#endif
    if (capreq_has_ver(cnfl))
        return pkg_match_req(spkg, cnfl, 1 /* strict */);

    return 1;
}

/* Does the entry of pkg name spkg, a package with a capability of its name? */
static int cnfl_names_pkg(const struct pkg *pkg, struct capreq *cnfl,
                          const struct pkg *spkg)
{
    /* bastard conflicts are direct */
    if (capreq_is_bastard(cnfl) && pkg_cmp_name(pkg, spkg) != 0)
        return 0;

    if (!cnfl_matches_pkg(cnfl, spkg))
        return 0;

    /* do not conflict with myself */
    if (spkg == pkg)
        return 0;

    /* multilib */
    if (pkg_cmp_name_evr(spkg, pkg) == 0 && pkg_cmp_arch(spkg, pkg) != 0)
        return 0;

    return 1;
}

static
tn_array *get_conflicted(int indent, struct pkgset *ps,
                         const struct pkg *pkg, struct capreq *cnfl, tn_array *re)
{
    const struct capreq_idx_ent *ent;
    const char *cnflname = capreq_name(cnfl);

    pkgset__index_caps(ps);

    if ((ent = capreq_idx_lookup(&ps->cap_idx, cnflname, capreq_name_len(cnfl)))) {
        struct pkg **suspkgs = (struct pkg **)ent->pkgs;
        int nmatch = 0;
        msg_i(4, indent, "cnfl %-35s --> ",  capreq_snprintf_s(cnfl));

        for (unsigned i = 0; i < ent->items; i++) {
            struct pkg *spkg = suspkgs[i];
            msg_i(4, indent, "sus %s->%s", pkg_id(pkg), pkg_id(spkg));
            if (!cnfl_names_pkg(pkg, cnfl, spkg))
                continue;

            msg_i(4, indent, "_%s, ", pkg_id(spkg));

            struct reqpkg *cnflpkg = NULL;
            if (re) {
                struct reqpkg tmp_spkg = { spkg, NULL, 0 };
                cnflpkg = n_array_bsearch(re, &tmp_spkg);
            } else {
                re = reqpkgs_array_new(4);
            }

            if (cnflpkg != NULL) {
                if (capreq_is_obsl(cnfl))
                    cnflpkg->flags |= REQPKG_OBSOLETE;

            } else {
                cnflpkg = reqpkg_new(spkg, cnfl, REQPKG_CONFLICT, 0);
                if (capreq_is_obsl(cnfl))
                    cnflpkg->flags |= REQPKG_OBSOLETE;

                n_array_push(re, cnflpkg);
            }
            nmatch++;
        }

        if (nmatch == 0)
            msg_i(4, indent, "_UNMATCHED\n");
        else
            msg_i(4, indent, "\n");
    }

    return re;
}

tn_array *pkgset_get_conflicted_packages(int indent, struct pkgset *ps, const struct pkg *pkg)
{
    if (pkg->cnfls == NULL) {
        return NULL;
    }

    tn_array *re = NULL;
    for (int i=0; i < n_array_size(pkg->cnfls); i++) {
        struct capreq *cnfl = n_array_nth(pkg->cnfls, i);
        //if (capreq_is_obsl(cnfl)) // XXX
        //    continue;

        re = get_conflicted(indent, ps, pkg, cnfl, re);
    }

    if (re && n_array_size(re) == 0)
        n_array_cfree(&re);

    return re;
}

/* Does a Conflicts or an Obsoletes of pkg name the other package? What
   pkgset_get_conflicted_packages() says of one pair, with no list made,
   and a path named counts if it is a file of the other package: the index
   of capabilities holds no files */
int pkg_conflicts_with(const struct pkg *pkg, const struct pkg *with)
{
    for (int i = 0; pkg->cnfls && i < n_array_size(pkg->cnfls); i++) {
        struct capreq *cnfl = n_array_nth(pkg->cnfls, i);

        if (pkg_provides_or_owns(with, cnfl) && cnfl_names_pkg(pkg, cnfl, with))
            return 1;
    }

    return 0;
}


/* Does a capability of pkg satisfy one of spkg's requirements of capname? */
static bool satisfies_req_of(const struct pkg *pkg, const struct pkg *spkg,
                             const char *capname)
{
    for (int i = 0; spkg->reqs && i < n_array_size(spkg->reqs); i++) {
        const struct capreq *req = n_array_nth(spkg->reqs, i);

        if (strcmp(capreq_name(req), capname) == 0 &&
            pkg_match_req(pkg, req, 1 /* strict */))
            return true;
    }

    return false;
}

static
tn_array *get_reqby(int indent, struct pkgset *ps,
                    const struct pkg *pkg, const struct capreq *cap, tn_array *re)
{
    const struct capreq_idx_ent *ent;
    const char *capname = capreq_name(cap);

    pkgset__index_reqs(ps);

    if ((ent = capreq_idx_lookup(&ps->req_idx, capname, capreq_name_len(cap)))) {
        struct pkg **suspkgs = (struct pkg **)ent->pkgs;
        int nmatch = 0;
        msg_i(4, indent, "cap %-35s --> ",  capreq_snprintf_s(cap));

        for (unsigned i = 0; i < ent->items; i++) {
            struct pkg *spkg = suspkgs[i];
            msg_i(4, indent, "sus %s->%s", pkg_id(pkg), pkg_id(spkg));

            if (!satisfies_req_of(pkg, spkg, capname))
                continue;

            /* do not require myself */
            if (spkg == pkg)
                continue;

            /* multilib */
            if (pkg_cmp_name_evr(spkg, pkg) == 0 && pkg_cmp_arch(spkg, pkg) != 0)
                continue;

            msg_i(4, indent, "_%s, ", pkg_id(spkg));

            struct pkg *rrpkg = NULL;
            if (re) {
                rrpkg = n_array_bsearch(re, spkg);
            } else {
                re = pkgs_array_new(4);
            }

            if (rrpkg == NULL) {
                n_array_push(re, pkg_link(spkg));
            }
            nmatch++;
        }

        if (nmatch == 0)
            msg_i(4, indent, "_UNMATCHED\n");
        else
            msg_i(4, indent, "\n");
    }

    return re;
}

tn_array *pkgset_get_requiredby_packages(int indent, struct pkgset *ps,
                                         const struct pkg *pkg)
{
    struct pkg_cap_iter *it;
    const struct capreq *cap;
    tn_array *re = NULL;

    it = pkg_cap_iter_new_ex(pkg, PKG_CAP_ITER_NOFL);
    while ((cap = pkg_cap_iter_get(it)))
        re = get_reqby(indent, ps, pkg, cap, re);
    pkg_cap_iter_free(it);

    if (re && n_array_size(re) == 0)
        n_array_cfree(&re);

    return re;
}
