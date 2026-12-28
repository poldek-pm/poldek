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

#include "ictx.h"

static int skip_boolean_dep(const struct capreq *cr) {
    if (capreq_is_boolean(cr)) {
        logn(LOGWARN, "%s: skipping boolean dependency (not supported yet)",
             capreq_stra(cr));
        return 1;
    }
    return 0;
}

static
tn_array *filter_out_olders(struct i3ctx *ictx, tn_array *pkgs,
                            const struct pkg *pkg)
{
    int i;
    tn_array *tmp = n_array_clone(pkgs);

    for (i=0; i < n_array_size(pkgs); i++) {
        struct pkg *p = n_array_nth(pkgs, i);
        int cmprc;

        if ((cmprc = pkg_cmp_evr(p, pkg)) == 0)
            continue;

        if (cmprc > 0 && poldek_ts_issetf(ictx->ts, POLDEK_TS_DOWNGRADE))
            continue;

        if (cmprc < 0 && !poldek_ts_issetf(ictx->ts, POLDEK_TS_DOWNGRADE))
            continue;

        n_array_push(tmp, pkg_link(p));
    }

    if (n_array_size(tmp) == 0)
        n_array_cfree(&tmp);

    return tmp;
}

static int req_score(int indent, struct i3ctx *ictx, const struct pkg *pkg)
{
    int iscore = iset_reqs_score(ictx->inset, pkg);
    int uscore = iset_reqs_score(ictx->unset, pkg);

    tracef(indent, "- %s -> iscore %d, uscore %d => %d", pkg_id(pkg),
           iscore, uscore, iscore - uscore);

    return iscore - uscore;
}

static
struct pkg *choose_successor(int indent, struct i3ctx *ictx,
                             const struct pkg *pkg, tn_array *candidates)
{
    struct pkg *selected_pkg;
    int i, max_score = 0;

    selected_pkg = n_array_nth(candidates, 0); /* first default */

    for (i=0; i < n_array_size(candidates); i++) {
        struct pkg *cpkg = n_array_nth(candidates, i);
        int score = req_score(indent+1, ictx, cpkg);
        trace(indent, "- %d. %s -> score %d", i, pkg_id(cpkg), score);

        if (max_score < score) {
            max_score = score;
            selected_pkg = cpkg;
	}
    }
    tracef(indent, "RET %s (for %s)",
           selected_pkg ? pkg_id(selected_pkg) : "NULL", pkg_id(pkg));

    return selected_pkg;
}

static
struct pkg *choose_successor_MULTILIB(int indent, struct i3ctx *ictx,
                                      const struct pkg *pkg, tn_array *candidates)
{
    struct pkg *selected_pkg = NULL;
    int nconsidered = 0, nuncolored = 0;
    int max_score = 0, *scores;
    int i;

    scores = alloca(sizeof(*scores) * n_array_size(candidates));

    for (i=0; i < n_array_size(candidates); i++) {
        struct pkg *cpkg = n_array_nth(candidates, i);
        scores[i] = 0;

	// extra 100 points for arch compatible
	if (pkg_is_kind_of(cpkg, pkg) && pkg_is_arch_compat(cpkg, pkg)) {
	    scores[i] += 100;
	}

        int rscore = req_score(indent+1, ictx, cpkg);
        scores[i] += rscore;

        if (pkg->color == 0 && cpkg->color == 0) { /* both uncolored  */
            scores[i] += 1;
            if (pkg_is_kind_of(cpkg, pkg))
                scores[i] += 2;
            nuncolored++;

        } else if (pkg->color == 0) {  /* no color -> use arch */
            if (pkg_is_kind_of(cpkg, pkg))
                scores[i] += 1;

        } else if (pkg_is_colored_like(cpkg, pkg)) {
            scores[i] += 2;
        }

        trace(indent, "- %d. %s -> color %d, score %d", i, pkg_id(cpkg),
              cpkg->color, scores[i]);

	if (max_score < scores[i]) {
	    max_score = scores[i];
	    selected_pkg = cpkg;
	}

        nconsidered++;
    }

    if (max_score == 0)         /* noone fits */
        selected_pkg = NULL;

    /* if all candidates are pair-uncolored and scored the same
       then use arch score */
    if (nuncolored == nconsidered) {
        int all_scores_equal = 1;
        int v = scores[0], best_arch_score = INT_MAX;

        n_assert(max_score > 0);
        for (i=1; i < n_array_size(candidates); i++) {
            if (v != scores[i]) {
                all_scores_equal = 0;
                break;
            }
        }

        if (!all_scores_equal)
            goto l_end;

        /* add arch_score */
        for (i=0; i < n_array_size(candidates); i++) {
            struct pkg *p = n_array_nth(candidates, i);
            v = pkg_arch_score(p);

            if (v < best_arch_score) {
                best_arch_score = v;
                selected_pkg = p;
            }

            trace(indent + 2, "-- %d. %s -> archscore %d", i, pkg_id(p), v);
        }
    }

l_end:
    tracef(indent, "RET %s (for %s)",
           selected_pkg ? pkg_id(selected_pkg) : "NULL", pkg_id(pkg));

    return selected_pkg;
}


static struct pkg *select_successor(int indent, struct i3ctx *ictx,
                                    const struct pkg *pkg)
{
    struct pkg *selected_pkg = NULL;
    tn_array *pkgs, *tmp;

    tracef(indent, "%s (c=%d)", pkg_id(pkg), pkg->color);
    indent += 2;

    if ((pkgs = pkgset_search(ictx->ps, PS_SEARCH_NAME, pkg->name)) == NULL) {
        tracef(indent, "%s not found, return", pkg->name);
        return NULL;
    }

    if ((tmp = filter_out_olders(ictx, pkgs, pkg)) == NULL) {
        n_array_free(pkgs);
        tracef(indent, "%s not found, return", pkg->name);
        return NULL;
    }

    n_array_free(pkgs);
    pkgs = tmp;

    if (poldek_conf_MULTILIB)
        selected_pkg = choose_successor_MULTILIB(indent, ictx, pkg, pkgs);
    else
        selected_pkg = choose_successor(indent, ictx, pkg, pkgs);

    n_array_cfree(&pkgs);
    return selected_pkg;
}

/* detect which package capability has "replaces" meaning, if any */
static const char *get_replacemeant_capname(const struct pkg *pkg)
{
    int i;
    for (i=0; i < n_tuple_size(pkg->cnfls); i++) {
        struct capreq *cnfl = n_tuple_nth(pkg->cnfls, i);

        if (capreq_versioned(cnfl) || !capreq_is_obsl(cnfl))
            continue;

        if (pkg_caps_match_req(pkg, cnfl, 0)) /* self satisfied? */
            return capreq_name(cnfl);
    }

    return NULL;
}

/* PLD uses Obsoletes/Provides pairs as Replaces: capability */
static const char *are_equivalents(const struct pkg *p1, const struct pkg *p2)
{
    const char *cap1, *cap2 = NULL;

    /* no Obsoletes? */
    if (p1->cnfls == NULL || p2->cnfls == NULL)
        return NULL;

    if ((cap1 = get_replacemeant_capname(p1)) == NULL)
        return NULL;

    if ((cap2 = get_replacemeant_capname(p2)) == NULL)
        return NULL;

    DBGF("%s %s -> %s\n", pkg_id(p1), pkg_id(p2), cap1);

    if (n_str_ne(cap1, cap2))
        return NULL;

    return cap1;
}

static
struct pkg *find_successor_by(int indent, struct i3ctx *ictx,
                              const struct pkg *pkg, enum pkgset_search_tag tag)
{
    struct pkg *bypkg = NULL;
    tn_array *pkgs, *tmp;
    int i, best_i;

    n_assert(tag == PS_SEARCH_OBSL || tag == PS_SEARCH_CAP);
    if ((pkgs = pkgset_search(ictx->ps, tag, pkg->name)) == NULL) {
        tracef(indent, "%s: successor not found", pkg_id(pkg));
        return NULL;
    }

    tracef(indent, "%s: found %d package(s)", pkg_id(pkg), n_array_size(pkgs));
    indent += 1;

    /* filter out equivalents */
    tmp = n_array_clone(pkgs);
    for (i=0; i < n_array_size(pkgs); i++) {
        struct pkg *p = n_array_nth(pkgs, i);

        if (pkg_cmp_name(pkg, p) == 0) /* same packages */
            continue;

        if (are_equivalents(pkg, p)) {
            trace(indent, "- skipped equivalent %s", pkg_id(p));
            continue;
        }

        n_array_push(tmp, pkg_link(p));
        trace(indent, "- trying %s", pkg_id(p));
    }
    n_array_free(pkgs);
    pkgs = tmp;

    if (n_array_size(pkgs) == 0) {
        n_array_free(pkgs);
        tracef(indent, "%s: successor not found", pkg_id(pkg));
        return NULL;
    }

    trace(indent, "testing %d package(s)", n_array_size(pkgs));
    if ((best_i = i3_select_best_pkg(indent + 2, ictx, pkg, pkgs)) == -1) {
        /* can be in multilib mode */
        n_array_free(pkgs);
        return NULL;
    }

    bypkg = n_array_nth(pkgs, best_i);
    n_array_free(pkgs);

    DBGF("%s -> %s\n", pkg_id(pkg), bypkg ? pkg_id(bypkg) : "NONE");
    return bypkg;
}

struct successor {
    struct pkg *realpkg; /* not null if found */
    struct pkg *pkg;     /* not null if found and qualified as successor */
    int8_t by_obsoletes;    /* true if found using Obsoletes */
};

static struct pkg *find_successor(int indent, struct i3ctx *ictx,
                                  const struct pkg *pkg, struct successor *succ)
{

    struct pkg *p;
    int is_marked = 0, by_obsoletes = 0;

    memset(succ, 0, sizeof(*succ));

    if ((p = select_successor(indent, ictx, pkg)) == NULL) {
        if (ictx->ts->getop(ictx->ts, POLDEK_OP_OBSOLETES)) {
            /* anybody provides, or obsoletes me? */
            p = find_successor_by(indent, ictx, pkg, PS_SEARCH_CAP);
            if (p == NULL) {
                p = find_successor_by(indent, ictx, pkg, PS_SEARCH_OBSL);
                by_obsoletes = 1;
            }
        }
    }

    if (p == NULL)
        return NULL;

    if (i3_is_marked(ictx, p) || pkg_is_marked_i(ictx->ts->pms, p))
        is_marked = 1;

    succ->realpkg = p;
    succ->by_obsoletes = by_obsoletes;
    succ->pkg = p;

    tracef(indent, "successor of %s is %s, marked=%s",
           pkg_id(pkg),
           succ->realpkg != NULL ? pkg_id(succ->realpkg) : "(null)",
           is_marked ? "yes": "no");

    return p;
}

static int try_to_upgrade_orphan(int indent, struct i3ctx *ictx,
                                 struct pkg *pkg, struct capreq *req,
                                 const struct pkg *req_satisfier)
{
    struct successor succ;
    struct pkg *sucpkg;
    char *message = NULL;
    int install = 0;

    tracef(indent, "%s req: %s (satisfied=%s)", pkg_id(pkg),
           capreq_stra(req), req_satisfier ? "yes": "no");

    if ((sucpkg = find_successor(indent + 2, ictx, pkg, &succ)) == NULL) {
        if (!req_satisfier) {
            /* no successor and unmet req => pkg is candidate to be removed */
            ;
        }
        return 0;
    }
    /* already in inset or will be there soon */
    if (i3_is_marked(ictx, sucpkg) || pkg_is_marked_i(ictx->ts->pms, sucpkg)) {
        message = "already marked";
        install = 1;
        goto l_end;
    }

    const struct capreq *sureq = pkg_requires_cap(sucpkg, req);
    if (sureq) {
        message = "successor requires req too";
        install = 0;

    } else {
        if (succ.by_obsoletes)
            message = "by Obsoletes tag";

        else if (ictx->ts->getop(ictx->ts, POLDEK_OP_GREEDY))
            message = "upgrade resolves req";

        install = 1;
    }

l_end:
    if (!install) {
        tracef(indent, "- %s: do not upgrading orphan by %s (%s) %s%s%s", pkg_id(sucpkg),
               capreq_stra(req), sureq ? capreq_stra(sureq) : "none",
               message ? " (":"", message ? message:"", message ? ")":"");

    } else {
        struct i3pkg *i3tomark = i3pkg_new(sucpkg, 0, pkg, req, I3PKGBY_GREEDY);

        tracef(indent, "- %s: upgrading orphan%s%s%s", pkg_id(sucpkg),
	       message ? " (":"", message ? message:"", message ? ")":"");

        i3_process_package(indent, ictx, i3tomark);
        i3pkg_free(i3tomark);
    }

    return install;
}

/* A boolean requirement of installed pkg the transaction breaks, handled as
   a plain one: install what it comes down to or upgrade pkg, else report */
static int process_orphan_boolreq(int indent, struct i3ctx *ictx,
                                  struct pkg *pkg, struct capreq *req)
{
    struct poldek_ts *ts = ictx->ts;
    int greedy = ts->getop(ts, POLDEK_OP_GREEDY), giveup = 0, ok = 1, done = 0;
    tn_array *parts, *tomarks, *tomark_cands;

    if (i3_boolreq_holds(indent, ictx, pkg, req))
        return 1;

    if (greedy && try_to_upgrade_orphan(indent, ictx, pkg, req, NULL))
        return 1;

    /* each package to install and its equivalents */
    tomarks = pkgs_array_new(4);
    tomark_cands = n_array_new(4, (tn_fn_free)n_array_free, NULL);

    parts = i3_boolreq_unmet(indent, ictx, pkg, req);
    for (int i = 0; ok && parts && i < n_array_size(parts); i++) {
        tn_array *cands = n_array_dup(n_array_nth(parts, i), (tn_fn_dup)pkg_link);
        struct pkg *tomark = NULL;

        if (!i3_pick_pkg(indent, ictx, pkg, cands, &tomark) || tomark == NULL) {
            ok = 0;

        } else if (iset_has_kind_of_pkg(ictx->unset, tomark)) {
            ok = 0;             /* a version of what goes away */
            giveup = 1;

        } else {
            n_array_push(tomarks, pkg_link(tomark));
            n_array_push(tomark_cands, cands);
            continue;
        }
        n_array_free(cands);
    }
    /* it does not hold, so with nothing to install it stays broken */
    if (parts == NULL || n_array_size(tomarks) == 0)
        ok = 0;
    n_array_cfree(&parts);

    if (ok && ts->getop(ts, POLDEK_OP_FOLLOW)) {
        for (int i = 0; i < n_array_size(tomarks); i++) {
            struct pkg *tomark = n_array_nth(tomarks, i);
            tn_array *cands = n_array_nth(tomark_cands, i);
            struct i3pkg *i3tomark;

            if (i3_is_user_choosable_equiv(ts) && n_array_size(cands) > 1) {
                tomark = i3_choose_provider(ictx, pkg, req, cands, tomark);
                if (tomark == NULL) /* q or n */
                    break;
            }

            i3tomark = i3pkg_new(tomark, 0, pkg, req, I3PKGBY_ORPHAN);
            i3_process_package(indent, ictx, i3tomark);
            i3pkg_free(i3tomark);
        }
        done = 1;
    }

    n_array_free(tomark_cands);
    n_array_free(tomarks);

    if (done)
        return 1;

    /* as for a plain one: upgrade pkg only if there is nothing to install */
    if (!greedy && !ok && !giveup &&
        try_to_upgrade_orphan(indent, ictx, pkg, req, NULL))
        return 1;

    i3_error(ictx, pkg, I3ERR_REQUIREDBY, _("%s is required by installed %s"),
             capreq_stra(req), pkg_id(pkg));
    return 1;
}

static int process_orphan_req(int indent, struct i3ctx *ictx,
                              struct pkg *pkg, struct capreq *req)

{
    struct poldek_ts *ts = ictx->ts; /* just for short */
    struct pkg       *tomark = NULL, *toremove = NULL;
    tn_array         *candidates = NULL;
    const char       *strreq;
    int              giveup = 0, indentt = indent + 1;

    if (booldep_is_boolean_req(req))
        return process_orphan_boolreq(indent, ictx, pkg, req);

    strreq = capreq_stra(req);
    tracef(indent, "%s, req: %s (%s)", pkg_id(pkg), capreq_stra(req), strreq);

    /* skip foreign (not provided by uninstalled) dependencies */
    if (!iset_provides(ictx->unset, req)) {
        logn(LOGERR, "%s: %s skipped foreign requirement "
             "(internal, non-critical, please report it)",
             pkg_id(pkg), strreq);
        goto l_end;
    }

    //if (i3_is_user_choosable_equiv(ts))
    candidates = pkgs_array_new(8);
    if (i3_find_req(indent, ictx, pkg, req, &tomark, candidates)) { /* found? */
        if (tomark == NULL) {   /* found but nothing to install */
            trace(indentt, "- satisfied by being installed set");
            msgn_i(3, indent, "%s: satisfied by already installed set", strreq);
            goto l_end;
        }
    }

    /* satisfied by db? */
    if (i3_pkgdb_match_req(ictx, req)) {
        trace(indentt, "- satisfied by db");
        msgn_i(3, indent, "%s: satisfied by db", strreq);
        goto l_end;
    }

    /* try upgrade orphan if requirement not found or greedy mode */
    if (tomark == NULL || ts->getop(ts, POLDEK_OP_GREEDY)) {
        if (try_to_upgrade_orphan(indent, ictx, pkg, req, tomark))
            goto l_end;
    }

    if (tomark && (toremove = iset_has_kind_of_pkg(ictx->unset, tomark))) {
        tracef(indent, "%s is marked for removal (%s)", pkg_id(tomark),
               pkg_id(toremove));
        giveup = 1;
        i3_stop_processing(ictx, 1); /* loop, stop processing */
    }

    if (n_array_size(candidates) == 0)
        n_array_cfree(&candidates);
    else /* if they exists, must be more than one */
        n_assert(n_array_size(candidates) > 1);

    trace(indentt, "- %s: %s candidate is %s (installable=%s)", pkg_id(pkg),
          strreq, tomark ? pkg_id(tomark) : "none",
          toremove ? "no" : tomark ? "yes" : "-");

    /* to-mark candidates */
    if (tomark && toremove == NULL && ts->getop(ts, POLDEK_OP_FOLLOW)) {
        struct pkg *real_tomark = tomark;
        struct i3pkg *i3tomark;

        if (i3_is_user_choosable_equiv(ts) && candidates) {
            real_tomark = i3_choose_provider(ictx, pkg, req, candidates, tomark);
            if (real_tomark == NULL) /* q or n */
                goto l_end;
        }

        i3tomark = i3pkg_new(real_tomark, 0, pkg, req, I3PKGBY_ORPHAN);
        i3_process_package(indent, ictx, i3tomark);
        i3pkg_free(i3tomark);

        goto l_end;
    }

    /* unresolved req */
    if (giveup)
        i3_error(ictx, pkg, I3ERR_REQUIREDBY,
                 _("%s is required by installed %s, give up"), strreq, pkg_id(pkg));
    else
        i3_error(ictx, pkg, I3ERR_REQUIREDBY, _("%s is required by installed %s"),
                 strreq, pkg_id(pkg));

 l_end:
    n_array_cfree(&candidates);

    return 1;
}


int i3_process_orphan_requirements(int indent, struct i3ctx *ictx,
                                   struct pkg *pkg, tn_array *reqs)
{
    int i;

    if (sigint_reached() || ictx->abort)
        return 0;

    n_assert(pkg);
    n_assert(reqs);
    n_assert(pkg->reqs);

    tracef(indent, "%s as ORPHAN (nreqs=%d)", pkg_id(pkg), n_array_size(reqs));
    for (i=0; i < n_array_size(reqs); i++) {
        struct capreq *req = n_array_nth(reqs, i);

        if (capreq_is_prereq_un(req)) /* Requires(un), TODO: req_iter */
            continue;

        if (capreq_is_rpmlib(req))
            continue;

        /* obsoleted by greedy mark */
        if (i3_is_marked_for_removal(ictx, pkg)) {
            trace(indent, "%s: obsoleted, return", pkg_id(pkg));
            return 1;  /* no n_array_free(reqs) needed -> ORPHAN */
        }

        process_orphan_req(indent, ictx, pkg, req);
        i3_return_zero_if_stoppped(ictx);
    }

    return 1;
}

static int number_of_non_blacks(struct i3ctx *ictx, tn_array *pkgs)
{
    int i, n = 0;

    for (i=0; i < n_array_size(pkgs); i++) {
        if (!pkg_isset_mf(ictx->processed, n_array_nth(pkgs, i),
                          PKGMARK_BLACK))
            n++;
    }

    return n;

}


// i3pkg - package to be installed
// req - dependency we are looking for
static int process_req(int indent, struct i3ctx *ictx,
                       struct i3pkg *i3pkg, const struct capreq *req)
{
    struct poldek_ts *ts = ictx->ts; /* just for short */
    struct pkg       *pkg, *tomark = NULL;
    tn_array         *candidates = NULL;
    const char       *strreq, *errfmt;
    int              rc = 1, indentt = indent + 1;

    i3_return_zero_if_stoppped(ictx);

    pkg = i3pkg->pkg;
    strreq = capreq_stra(req);

    if (!capreq_is_rpmlib(req)) {
        tracef(indent, "%s, req: %s", pkg_id(pkg), strreq);
    }

    if (capreq_is_rpmlib(req) && pkgset_pm_satisfies(ictx->ps, req)) {
        msgn_i(4, indent, "%s: satisfied by pm", strreq);
        goto l_end;
    }

    if (i3_pkgdb_match_req(ictx, req)) {
        trace(indentt, "- satisfied by db");
        msgn_i(3, indent, "%s: satisfied by db", strreq);
        goto l_end;
    }

    //if (i3_is_user_choosable_equiv(ts))
    candidates = pkgs_array_new(8);
    if (i3_find_req(indent, ictx, pkg, req, &tomark, candidates)) {
        if (tomark == NULL) {
            trace(indentt, "- satisfied by being installed set");
            msgn_i(3, indent, "%s: satisfied by already installed set", strreq);
            goto l_end;
        }
    }

    if (n_array_size(candidates) == 0)
        n_array_cfree(&candidates);
    else /* if they exists, must be more than one */
        n_assert(n_array_size(candidates) > 1);

    trace(indentt, "- %s: %s candidate is %s", pkg_id(pkg), strreq,
          tomark ? pkg_id(tomark) : "(null)");

    /* to-mark candidates */
    if (tomark && ts->getop(ts, POLDEK_OP_FOLLOW)) {
        struct pkg      *real_tomark = tomark;
        struct i3pkg    *i3tomark = NULL;
        enum i3_byflag  byflag = I3PKGBY_REQ;
        int             i3pkg_flag = 0;

        if (i3_is_user_choosable_equiv(ts) && candidates) {
            real_tomark = i3_choose_provider(ictx, pkg, req, candidates, tomark);
            if (real_tomark == NULL) { /* q or n */
                rc = 0;
                goto l_end;
            }
        }

        i3pkg->flags &= ~I3PKG_CROSSROAD;
        if (candidates) {
            if (n_array_size(candidates) < 2) {
                logn(LOGWARN, "Assertion failed! Please rerun poldek with env POLDEK_TRACE=1"
                     " and send log to %s", poldek_BUG_MAILADDR);
            }

            if (number_of_non_blacks(ictx, candidates) > 1) {
                /* mark current package as crossroad and propagate mark down */
                i3pkg->flags |= I3PKG_CROSSROAD;
                //i3pkg_flag |= I3PKG_CROSSROAD_INDIR;
                trace(indentt, "%s is a crossroad", pkg_id(pkg));
            }
#if ENABLE_TRACE
            DBGF("number_of_non_blacks %d\n", number_of_non_blacks(ictx, candidates));
            pkgs_array_dump(candidates, "candidates");
#endif
        }

        if (i3pkg->flags & I3PKG_BACKTRACKABLE) {
            DBGF("%s INDIRECT\n", pkg_id(pkg));
            i3pkg_flag |= I3PKG_CROSSROAD_INDIR;
        }


        i3tomark = i3pkg_new(real_tomark, i3pkg_flag, pkg, req, byflag);
        rc = i3_process_package(indent, ictx, i3tomark);
        i3pkg_free(i3tomark);
        goto l_end;
    }

    if (i3_is_foreign_req(ictx, req)) {
        msgn_i(2, indent, "%s: foreign requirement %s skipped", pkg_id(pkg), strreq);
        ictx->nforeign++;
        goto l_end;
    }

    /* unresolved req */
    if (capreq_is_rpmlib(req))
        errfmt = _("%s: req %s not found, upgrade rpm");
    else
        errfmt = _("%s: req %s not found");

    i3_error(ictx, pkg, I3ERR_NOTFOUND, errfmt, pkg_id(pkg), strreq);
    rc = 0;

 l_end:
    n_array_cfree(&candidates);

    return rc;
}

/* the answers the tests give in POLDEK_TESTING_WITH_SUGGESTS (07-depsolver),
   besides the name of the one suggested package to take */
#define AUTOCHOICE_ALL   "all"    /* every suggested package */
#define AUTOCHOICE_ABORT "abort"  /* as 'q' to the question */

static tn_array *with_suggests(int indent, struct i3ctx *ictx, struct pkg *pkg)
{
    tn_array *suggests = NULL, *choices = NULL;
    struct pkg *oldpkg = NULL;
    char *autochoice = NULL;    /* testing only */
    int i, answer;

    if (pkg->sugs == NULL)
        return NULL;

    if (sigint_reached() || ictx->abort)
        return NULL;

    /* tests automation */
    if (poldek__is_in_testing_mode()) {
        autochoice = getenv("POLDEK_TESTING_WITH_SUGGESTS");
    }

    if (!autochoice && !i3_is_user_choosable_equiv(ictx->ts))
        return NULL;

    /* if we have errors already, don't bug the user with more questions */
    if (i3_get_nerrors(ictx, I3ERR_CLASS_DEP|I3ERR_CLASS_CNFL))
        return NULL;

    tracef(indent, "%s", pkg_id(pkg));

    /* gets old version of pkg (from marked for removal) */
    oldpkg = iset_has_kind_of_pkg(ictx->unset, pkg);

    suggests = capreq_arr_new(4);
    n_array_ctl_set_freefn(suggests, NULL); /* 'weak' ref */

    for (i=0; i < n_tuple_size(pkg->sugs); i++) {
        struct capreq *req = n_tuple_nth(pkg->sugs, i);
        struct pkg *tomark = NULL;
        const char *reqstr = capreq_stra(req);

        //trace(indent, "%d) suggested %s", i, reqstr);
        if (skip_boolean_dep(req)) // TODO boolean dep
            continue;

        if (iset_provides(ictx->inset, req)) {
            trace(indent, "- %s: already marked", reqstr);
            continue;
        }

        if (i3_pkgdb_match_req(ictx, req)) {
            trace(indent, "- %s: satisfied by db", reqstr);
            continue;
        }

	/* on upgrade don't suggest package skipped during installation */
        if (oldpkg && capreqs_contains(oldpkg->sugs, capreq_name(req))) {
    	    trace(indent, "- %s: skipped on install -> don't suggest on upgrade", reqstr);
    	    continue;
        }

        if (!i3_find_req(indent, ictx, pkg, req, &tomark, NULL)) {
            logn(LOGWARN, _("%s: suggested %s not found, skipped"), pkg_id(pkg), reqstr);
            continue;

        } else if (tomark == NULL) {
            trace(indent, "- %s: satisfied by being installed set", reqstr);
            continue;
        }

        if (autochoice && n_str_ne(autochoice, AUTOCHOICE_ALL) &&
            n_str_ne(autochoice, AUTOCHOICE_ABORT) &&
            n_str_ne(autochoice, capreq_name(req))) {
            trace(indent, "- %s: skipped by autochoice (%s)", reqstr, autochoice);
            continue;
        }

        trace(indent, "- %s: selected to be choosen by user", reqstr);
        n_array_push(suggests, req);
    }

    if (n_array_size(suggests) == 0) {
        n_array_free(suggests);
        return NULL;
    }

    if (autochoice && n_str_ne(autochoice, AUTOCHOICE_ABORT))
        return suggests;

    choices = n_array_clone(suggests);
    n_array_ctl_set_freefn(choices, NULL); /* 'weak' ref */

    answer = autochoice ? POLDEK_ANSWER_ABORT : poldek__choose_suggests(ictx->ts, pkg, suggests, choices, 0);
    switch (answer) {
	/* do not install any of suggested packages */
	case 0:
	    n_array_free(choices);
	    n_array_cfree(&suggests);
	    break;
	/* user aborted */
	case POLDEK_ANSWER_ABORT:
	    n_array_free(choices);
	    n_array_cfree(&suggests);
	    i3_cancel(ictx);
	    break;
	/* install all suggested packages */
	case 1:
	    n_array_free(choices);
	    break;
	/* select some of */
	case 2:
	    if (n_array_size(choices) == 0) {
		n_array_free(choices);
		n_array_cfree(&suggests);
	    } else {
		n_array_free(suggests);
		suggests = choices;
	    }
	    break;
	default:
	    n_assert(0);
    }

    return suggests;
}

#if UNUSED_FUNCTION__
static int suggests_contains(tn_array *suggests, const struct capreq *req)
{
    int i;

    i = capreq_arr_find(suggests, capreq_name(req));
    if (i >= 0 && capreq_cmp_name_evr(n_array_nth(suggests, i), req) == 0)
        return 1;
    return 0;
}
#endif

int i3_process_pkg_requirements(int indent, struct i3ctx *ictx,
                                struct i3pkg *i3pkg)
{
    struct poldek_ts    *ts = ictx->ts;
    struct pkg          *pkg = i3pkg->pkg;
    struct i3_req_iter  iter;
    const struct i3req  *i3req = NULL;

    unsigned            itflags = PKG_ITER_REQIN;
    int                 nerrors = 0, backtrack = 0;

    n_assert(pkg);
    n_assert(pkg->reqs);
    //n_assert(i3pkg->bypkg);

    if (sigint_reached() || ictx->abort)
        return 0;

    tracef(indent, "%s as NEW", pkg_id(pkg));

    i3_req_iter_init(&iter, indent, ictx, pkg, itflags);
    while ((i3req = i3_req_iter_get(&iter))) {
        int rc;
        const struct capreq *req = i3req->req;

        //n_assert(!capreq_is_boolean(req));

        if ((rc = process_req(indent, ictx, i3pkg, req)) <= 0) {
            nerrors++;
            if (rc < 0) {
                backtrack = 1;
                if (i3pkg->flags & I3PKG_BACKTRACKABLE)
                    break;
            }
        }
    }
    i3_req_iter_destroy(&iter);

    /* check for Suggests after processing Requires. Prevent cases where poldek
       asks for suggested package, even though it is required. */
    if (ts->getop(ts, POLDEK_OP_SUGGESTS) &&
        ts->getop(ts, POLDEK_OP_FOLLOW) && nerrors == 0) {
        tn_array *suggests = NULL;
	int i;

	suggests = with_suggests(indent + 2, ictx, pkg);

	if (suggests) {
	    for (i = 0; i < n_array_size(suggests); i++) {
		int rc;

		const struct capreq *req = n_array_nth(suggests, i);

		if ((rc = process_req(indent, ictx, i3pkg, req)) <= 0) {
        	    nerrors++;
        	    if (rc < 0) {
            		backtrack = 1;
            		if (i3pkg->flags & I3PKG_BACKTRACKABLE)
                	    break;
        	    }
    		}
	    }
	}
	n_array_cfree(&suggests);
    }

    if (backtrack && (i3pkg->flags & I3PKG_CROSSROAD)) {
        logn(LOGNOTICE, "Retrying to process %s", pkg_id(i3pkg->pkg));

        return i3_process_pkg_requirements(indent, ictx, i3pkg);
    }

    return nerrors == 0;
}
