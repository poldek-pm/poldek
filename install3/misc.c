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

/* *dbpkgp, when given, gets the newest installed instance (NULL when none),
   to pkg_free() */
int i3_is_pkg_installed(struct poldek_ts *ts, const struct pkg *pkg, int *cmprc,
                        struct pkg **dbpkgp)
{
    tn_array *dbpkgs = NULL;
    int n = 0, freshen = 0;

    if (dbpkgp)
        *dbpkgp = NULL;

    freshen = ts->getop(ts, POLDEK_OP_FRESHEN)
	    || poldek_ts_issetf(ts, POLDEK_TS_UPGRADE)
	    || poldek_ts_issetf(ts, POLDEK_TS_DOWNGRADE)
	    || poldek_ts_issetf(ts, POLDEK_TS_UPGRADEDIST);

    n = pkgdb_search(ts->db, &dbpkgs, PMTAG_NAME, pkg->name, NULL, PKG_LDNEVR);
    n_assert(n >= 0);

    if (n == 0) {
        n_assert(dbpkgs == NULL);
        return 0;
    }

    if (poldek_conf_MULTILIB) { /* filter out different architectures */
        tn_array *arr = n_array_clone(dbpkgs);

        //DBGF("pkg = %s\n", pkg_id(pkg));
        //pkgs_array_dump(dbpkgs, "before_multilib");
        for (int i=0; i < n_array_size(dbpkgs); i++) {
            struct pkg *dbpkg = n_array_nth(dbpkgs, i);

	    msgn(4, "from pkg %s.%s => to pkg %s-%s-%s.%s freshen:%d kind:%d up_arch:%d",
	    pkg_snprintf_s(dbpkg), pkg_arch(dbpkg), pkg->name, pkg->ver, pkg->rel, pkg_arch(pkg),
	    freshen, pkg_is_kind_of(dbpkg, pkg), pkg_is_arch_compat(dbpkg, pkg));

	    // if freshen (upgrade) preffer same arch but
	    // change from/to noarch depends on which pkg is noarch
	    // add package if pkg_is_kind_of (have same name and color)
            if (pkg_is_kind_of(dbpkg, pkg)
		&& !(freshen && !pkg_is_arch_compat(dbpkg, pkg)))
                n_array_push(arr, pkg_link(dbpkg));
        }

        n_array_cfree(&dbpkgs);
        dbpkgs = arr;
        n = n_array_size(arr);
        //pkgs_array_dump(dbpkgs, "after_multilib");
    }

    if (n) {
        if (n > 1) {
            /*
               order by E-V-R, DESC to compare with newest installed version
            */
            n_array_sort_ex(dbpkgs, (tn_fn_cmp)pkg_cmp_evr);
            n_array_reverse(dbpkgs);
        }

        struct pkg *dbpkg = n_array_nth(dbpkgs, 0);
        *cmprc = pkg_cmp_evr(pkg, dbpkg);
        if (dbpkgp)
            *dbpkgp = pkg_link(dbpkg);
    }

    n_array_free(dbpkgs);

    return n;
}

/* RET: 1 when holding is on and a hold mask matches pkg */
int i3_is_held(const struct poldek_ts *ts, struct pkg *pkg)
{
    struct pkgscore_s psc;
    int i;

    if (ts->hold_patterns == NULL || !ts->getop(ts, POLDEK_OP_HOLD))
        return 0;

    pkgscore_match_init(&psc, pkg);
    for (i=0; i < n_array_size(ts->hold_patterns); i++)
        if (pkgscore_match(&psc, n_array_nth(ts->hold_patterns, i)))
            return 1;

    return 0;
}

/* RET: 0 - not installable,  1 - installable,  -1 - something wrong */
int i3_is_pkg_installable(struct poldek_ts *ts, const struct pkg *pkg,
                          int is_hand_marked)
{
    int cmprc = 0, npkgs, installable = 1, freshen = 0, force;
    struct pkg *dbpkg;

    freshen = ts->getop(ts, POLDEK_OP_FRESHEN);
    force = ts->getop(ts, POLDEK_OP_FORCE);
    npkgs = i3_is_pkg_installed(ts, pkg, &cmprc, &dbpkg);

    /* if (npkgs > 1 && is_multiple)
           *is_multiple = 1;  */

    n_assert(npkgs >= 0);

    installable = 1;

    if (npkgs == 0) {
        if (is_hand_marked && freshen)
            installable = 0;

    } else if (cmprc != 0 && is_hand_marked && npkgs > 1 &&
               poldek_ts_issetf(ts, POLDEK_TS_UPGRADE) && force == 0) {
        if (ts->getop(ts, POLDEK_OP_MULTIINST)) {
            installable = 1;
        } else {
            logn(LOGERR, _("%s: multiple instances installed, give up"), pkg->name);
            installable = -1;
        }
    } else {
        /* upgrade flag is set for downgrade and reinstall too */
        if (cmprc <= 0 && force == 0 &&
            (poldek_ts_issetf(ts, POLDEK_TS_UPGRADE) || cmprc == 0)) {
            char *msg = "%s: %s version installed, %s";
            char *eqs = cmprc == 0 ? "equal" : "newer";
            char *skiped =  "skipped";
            char *giveup =  "give up";

            installable = 0;

            if (cmprc == 0 && poldek_ts_issetf(ts, POLDEK_TS_REINSTALL)) {
                installable = 1;

            } else if (cmprc < 0 && poldek_ts_issetf(ts, POLDEK_TS_DOWNGRADE)) {
                installable = 1;

            } else if (!is_hand_marked) {
                logn(LOGERR, msg, pkg_id(pkg), eqs, giveup);
                installable = -1;

            } else if (is_hand_marked && !freshen) { /* msg without "freshen" */
                msgn(0, msg, pkg_id(pkg), eqs, skiped);
            }
        }

        if (installable > 0 && poldek_ts_issetf(ts, POLDEK_TS_UPGRADE) &&
            ts->getop(ts, POLDEK_OP_HOLD) && pkg_is_scored(pkg, PKG_HELD)) {
            logn(LOGERR, _("%s: refusing to upgrade held package"),
                 pkg_id(pkg));
            installable = 0;

        /* the upgrade replaces the only instance; of several, it keeps
           all but one (handle_multiinsts()) */
        } else if (installable > 0 && poldek_ts_issetf(ts, POLDEK_TS_UPGRADE) &&
                   npkgs == 1 && i3_is_held(ts, dbpkg)) {
            logn(LOGERR, _("%s: refusing to upgrade held package"),
                 pkg_id(dbpkg));
            installable = 0;
        }
    }

    if (dbpkg)
        pkg_free(dbpkg);

    return installable;
}

static
int req_satisfiable(int indent, struct i3ctx *ictx,
                     const struct pkg *pkg, const struct capreq *req) {

    if (iset_provides(ictx->inset, req)) {
        tracef(indent, "%s %s => iset", pkg_id(pkg), capreq_stra(req));
        return 3;
    }

    if (i3_pkgdb_match_req(ictx, req)) {
        tracef(indent, "%s %s => dbset", pkg_id(pkg), capreq_stra(req));
        return 2;
    }

    if (pkgset_find_match_packages(ictx->ps, pkg, req, NULL, 1)) {
        tracef(indent, "%s %s => aset", pkg_id(pkg), capreq_stra(req));
        return 1;
    }

    tracef(indent, "%s %s => none", pkg_id(pkg), capreq_stra(req));
    return 0;
}

/* i.e score how many marker's requirements are satisfied by pkg */
static
int satisfiability_score(int indent, struct i3ctx *ictx,
                         const struct pkg *marker, const struct pkg *pkg)
{
    struct pkg_req_iter  *it = NULL;
    const struct capreq  *req = NULL;
    unsigned itflags = PKG_ITER_REQIN | PKG_ITER_REQDIR | PKG_ITER_REQSUG;
    int nyes = 0, nno = 0, nunmet = 0;

    n_assert(marker->reqs);

    it = pkg_req_iter_new(marker, itflags);
    while ((req = pkg_req_iter_get(it))) {
        if (pkg_satisfies_req(pkg, req, 1)) {
            nyes++;
        } else {
            nno++;
        }
    }
    pkg_req_iter_free(it);

    it = pkg_req_iter_new(pkg, itflags);
    while ((req = pkg_req_iter_get(it))) {
        if (!req_satisfiable(indent, ictx, pkg, req))
            nunmet++;
    }
    pkg_req_iter_free(it);

    if (nyes > 2 && nno == 0)               /* all requirements satisfied */
        return 3;

    if (nunmet > 0)
        return -1;

    if (nyes > 1)
        return 2;

    return 0;
}

struct candidate_score {
    int score;                  /* overall score */
    int satscore;               /* satisfiability score */
    int conflicts;              /* no of conflicts */
    int prefix_evr;             /* similarity score (name and/or EVR */
    int color;                  /* "color" score (multilib) */
    int arch;                   /* raw pm_arch_score() result */
    bool upgrade;               /* is candidate being upgraded */
    bool oth;                   /* are oth instances of pkg being installed */
};

static void score_candidate(int indent, struct i3ctx *ictx,
                           const struct pkg *marker, const struct pkg *pkg,
                           struct candidate_score *sc)
{
    memset(sc, 0, sizeof(*sc));

    tracef(indent, "%s, marker=%s", pkg_id(pkg), marker ? pkg_id(marker) : "(null)");
    indent += 1;

    if (pkg_isset_mf(ictx->processed, pkg, PKGMARK_BLACK)) {
        trace(indent, "%s score=-999", pkg_id(pkg));
        sc->score = -999;
        return;
    }

    /* same prefix  */
    if (marker && pkg_eq_name_prefix(marker, pkg)) {
        sc->prefix_evr += 1;
        if (pkg_cmp_evr(marker, pkg) == 0) /* same prefix && evr */
            sc->prefix_evr += 2;
        else if (pkg_cmp_ver(marker, pkg) == 0) /* same prefix && ver */
            sc->prefix_evr += 1;

        trace(indent, "- %s (prefix_evr=%d)", pkg_id(pkg), sc->prefix_evr);
    }

    /* same color or arch */
    if (marker && poldek_conf_MULTILIB) {
        if (pkg_is_colored_like(pkg, marker))
            sc->color += 2;
        else if (pkg_cmp_arch(pkg, marker) == 0)
            sc->color += 1;

        // extra 100 points for arch compatible
        if (/*pkg_is_kind_of(pkg, marker) && */pkg_is_arch_compat(pkg, marker))
            sc->color += 100;

        trace(indent, "- %s (color=%d)", pkg_id(pkg), sc->color);

        /* noarch score is 0, take pm's arch score */
        if (n_str_eq(pkg_arch(marker), "noarch")) {
            sc->arch = pkg_arch_score(pkg);
        }
        trace(indent, "- %s (arch=%d)", pkg_id(pkg), sc->arch);
    }

    if (marker) {
        sc->satscore = satisfiability_score(indent, ictx, marker, pkg);
        trace(indent, "- %s (satscore=%d)", pkg_id(pkg), sc->satscore);
    }

    int cmprc = 0;
    if (i3_is_pkg_installed(ictx->ts, pkg, &cmprc, NULL) && cmprc > 0) {
        if (!iset_has_kind_of_pkg(ictx->unset, pkg)) {
            sc->upgrade = true; /* already installed and upgradeable - sweet */
        }
    }

    trace(indent, "- %s (upgrade=%d)", pkg_id(pkg), sc->upgrade);

    sc->conflicts = i3_conflicts_with_marked(ictx, pkg);
    if (sc->conflicts > 0)
        trace(indent, "- %s (conflicts=%d)", pkg_id(pkg), sc->conflicts);

    if (i3_is_other_version_marked(ictx, pkg, NULL)) {
        trace(indent + 4, "%s: other version is already marked, skipped", pkg_id(pkg));
        sc->oth = true;
    } else if (poldek__is_in_testing_mode()) {
        const char *id = getenv("POLDEK_TESTING_SIMULATE_MULTILIB_CRASH");
        if (id && strcmp(pkg_id(pkg), id) == 0) {
            msgn(0, "Testing: simulate 'other_version_marked' for %s\n", id);
            sc->oth = true;
        }
    }

    sc->score = sc->satscore
        - (5 * sc->conflicts)
        + sc->prefix_evr
        + sc->color
        + (sc->upgrade ? 5 : 0)
        + (sc->oth ? -10 : 0);

    trace(indent, "=> %s's score=%d", pkg_id(pkg), sc->score);
}


static int do_select_best_pkg(int indent, struct i3ctx *ictx,
                              const struct pkg *marker, tn_array *candidates)
{
    int npkgs, nsame = 1, min_arch_score = INT_MAX;
    struct candidate_score *scores;

    npkgs = n_array_size(candidates);
    tracef(indent, "marker is %s, ncandidates=%d",
           marker ? pkg_id(marker) : "(null)", npkgs);

    n_assert(npkgs > 0);
    if (npkgs == 1)
        return 0;

    scores = alloca(npkgs * sizeof(*scores));
    memset(scores, 0, npkgs * sizeof(*scores));

    for (int i=0; i < n_array_size(candidates); i++) {
        struct pkg *pkg = n_array_nth(candidates, i);
        struct candidate_score *sc = &scores[i];

        score_candidate(indent+2, ictx, marker, pkg, sc);
        trace(indent, "- %d. %s (marked=%d, satscore=%d, score=%d)", i, pkg_id(pkg),
              i3_is_marked(ictx, pkg), sc->satscore, sc->score);

        if (min_arch_score > sc->arch)
            min_arch_score = sc->arch;

        if (i > 0) {
            struct pkg *prev = n_array_nth(candidates, i - 1);
            if (pkg_cmp_name(pkg, prev) == 0 && pkg_cmp_same_arch(pkg, prev)) {
                nsame++;
                trace(indent, "- same %s %s", pkg_id(pkg), pkg_id(prev));
            }
        }
    }

    int best_score = scores[0].score;
    int best_satscore = scores[0].satscore, worst_satscore = INT_MAX;
    int best_conflicts = INT_MAX, worst_conflicts = 0;
    int i_best = 0, i_best_sat = 0;

    /* need second loop to apply min_arch_score bonus */
    for (int i=0; i < npkgs; i++) {
        struct candidate_score *sc = &scores[i];

        /* bump best architecture */
        if (sc->arch == min_arch_score)
            sc->score += 1;

        if (sc->score > best_score) {
            best_score = sc->score;
            i_best = i;
        } else if (sc->score == best_score) {
            /* EVR tiebreaker: when scores are tied, prefer the
               candidate with the highest epoch-version-release.
               Without this, the winner is the first candidate in
               alphabetical name order, which systematically picks
               the oldest version (e.g. php4-program over
               php85-program when 23 packages provide /usr/bin/php).
               This is safe because version constraints are enforced
               before candidates reach scoring — only packages that
               satisfy the requirement are considered here.
               See also prepare_icap() for the --caplookup path. */
            struct pkg *pbest = n_array_nth(candidates, i_best);
            struct pkg *pcand = n_array_nth(candidates, i);
            if (pkg_cmp_evr(pcand, pbest) > 0) {
                i_best = i;
            }
        }

        if (sc->satscore > best_satscore) {
            best_satscore = sc->satscore;
            i_best_sat = i;
        }

        if (sc->satscore < worst_satscore)
            worst_satscore = sc->satscore;

        if (sc->conflicts < best_conflicts)
            best_conflicts = sc->conflicts;

        if (sc->conflicts > worst_conflicts)
            worst_conflicts = sc->conflicts;

        trace(indent, "%d. %s overall=%d sat=%d conflicts=%d\n", i,
              pkg_id(n_array_nth(candidates, i)), sc->score, sc->satscore, sc->conflicts);

    }

    trace(indent, "satscore: best=%d, worst=%d", best_satscore, worst_satscore);
    trace(indent, "conflicts: best=%d, worst=%d", best_conflicts, worst_conflicts);
    trace(indent, "best: i=%d, score=%d, sat=%d", i_best, best_score, scores[i_best].satscore);
    trace(indent+1, "bestsat: i=%d, sat=%d", i_best_sat, best_satscore);

    struct pkg *best = n_array_nth(candidates, i_best);

    /* all are the same package with different version, so do not even ask user about */
    if (nsame == npkgs && (pkg_cmp_ver(best, marker) == 0 || i_best == i_best_sat)) {
        trace(indent, "- candidates are the same, just take best fit %s", pkg_id(best));
        best = pkg_link(best);
        n_array_clean(candidates);
        n_array_push(candidates, best);
        i_best = 0;
    } else {
        bool trim_satscore = false;
        bool trim_conflicts = false;

        /* are there are packages with reqs that cannot be met?  */
        if (worst_satscore < 0 && best_satscore >= 0)
            trim_satscore = true;

        if (worst_conflicts > 0 && best_conflicts == 0)
            trim_conflicts = true;

        if (trim_satscore || trim_conflicts) {
            tn_array *copy = n_array_clone(candidates);
            int ii_best = -1;
            for (int i = 0; i < npkgs; i++) {
                struct candidate_score *sc = &scores[i];
                if (trim_satscore && sc->satscore < 0) {
                    trace(indent, "removed %d. %s with negative satscore", i,
                          pkg_id(n_array_nth(candidates, i)));

                } else if (trim_conflicts && sc->conflicts > 0) {
                    trace(indent, "removed %d. %s with conflicts", i,
                          pkg_id(n_array_nth(candidates, i)));
                } else {
                    struct pkg *pkg = n_array_nth(candidates, i);
                    if (pkg == best)
                        ii_best = n_array_size(copy);
                    n_array_push(copy, pkg_link(pkg));
                }
            }

            /* best has been removed */
            if (ii_best == -1 && n_array_size(copy) > 0) {
                ii_best = 0;
            }

            if (ii_best >= 0) {
                n_array_clean(candidates);
                n_array_concat_ex(candidates, copy, (tn_fn_dup)pkg_link);
                n_array_free(copy);
                i_best = ii_best;
                best = n_array_nth(candidates, ii_best);
            }
        }
    }

    struct pkg *xbest = n_array_nth(candidates, i_best);
    n_assert(xbest == best);

    n_assert(i_best >= 0);
    n_assert(i_best < n_array_size(candidates));

    trace(indent, "RET %d. %s, candidates=%d\n", i_best, pkg_id(best),
          n_array_size(candidates));

    return i_best;
}

int i3_select_best_pkg(int indent, struct i3ctx *ictx,
                        const struct pkg *marker, tn_array *candidates)
{
    tn_array *tmp = NULL;
    int i;

    DBGF("marker=%s, ncandiates=%d\n", pkg_id(marker), n_array_size(candidates));

    for (i=0; i < n_array_size(candidates); i++) {
        struct pkg *cand = n_array_nth(candidates, i);

        if (!pkg_isset_mf(ictx->processed, cand, PKGMARK_BLACK) &&
            pkg_is_colored_like(cand, marker)) {
            if (tmp == NULL)
                tmp = n_array_clone(candidates);

            n_array_push(tmp, pkg_link(cand));
            DBGF("cand[%d of %d] %s\n", n_array_size(tmp),
                 n_array_size(candidates), pkg_id(cand));
        }
    }

    if (tmp == NULL)                 /* no packages */
        return -1;

    i = do_select_best_pkg(indent, ictx, marker, tmp);
    n_array_cfree(&tmp);
    return i;
}


static inline int any_is_marked(struct i3ctx *ictx, tn_array *pkgs)
{
    int i;

    for (i=0; i < n_array_size(pkgs); i++)
        if (i3_is_marked(ictx, n_array_nth(pkgs, i)))
            return 1;

    return 0;
}

/* The depsolver's pick among pkgs, the packages meeting a requirement of
   pkg: 1 with *best_pkg NULL if one is marked already, 1 with *best_pkg to
   install, 0 if none can be; pkgs keeps the candidates left */
int i3_pick_pkg(int indent, struct i3ctx *ictx, const struct pkg *pkg,
                tn_array *pkgs, struct pkg **best_pkg)
{
    *best_pkg = NULL;

    for (int i = 0; i < n_array_size(pkgs); i++) {
        struct pkg *p = n_array_nth(pkgs, i);

        /* remove marked for removal items from suspected packages, but do it
           only when POLDEK_TS_REINSTALL is not set, otherwise removing and
           installing the same package is possible (when the same package
           exists in both available and already installed set) */
        if (!poldek_ts_issetf(ictx->ts, POLDEK_TS_REINSTALL) &&
            i3_is_marked_for_removal(ictx, p) && !i3_is_marked(ictx, p)) {
            n_array_remove_nth(pkgs, i--);

        /* remove marked as BLACK from suspected packages, they have broken deps */
        } else if (pkg_isset_mf(ictx->processed, p, PKGMARK_BLACK)) {
            trace(indent, "- marked as BLACK %s", pkg_id(p));
            n_array_remove_nth(pkgs, i--);
        }
    }

    if (n_array_size(pkgs) == 0)
        return 0;

    /* return found and *best_pkg=NULL if any package is already marked */
    if (!any_is_marked(ictx, pkgs)) {
        int best_i = do_select_best_pkg(indent, ictx, pkg, pkgs);
        *best_pkg = n_array_nth(pkgs, best_i);

        if (i3_is_other_version_marked(ictx, *best_pkg, NULL)) {
            *best_pkg = NULL;
            return 0;
        }
    }

    return 1;
}

int i3_find_req(int indent, struct i3ctx *ictx,
                const struct pkg *pkg, const struct capreq *req,
                struct pkg **best_pkg, tn_array *candidates)
{
    tn_array *suspkgs = NULL;
    int found = 0;

    *best_pkg = NULL;
    found = pkgset_find_match_packages(ictx->ps, pkg, req, &suspkgs, 1);//ictx->strict);

    //trace(indent, "PROMOTE pkg test satisfied %d", pkg_satisfies_req(pkg,req,1));

    if (!found)
        return 0;

    if (suspkgs == NULL)
        goto l_end;

    n_assert(n_array_size(suspkgs) > 0);
    found = i3_pick_pkg(indent, ictx, pkg, suspkgs, best_pkg);

l_end:

    if (candidates && suspkgs && n_array_size(suspkgs) > 1) {
        while (n_array_size(suspkgs)) {
            struct pkg *tmp_pkg = n_array_shift(suspkgs);
            n_array_push(candidates, tmp_pkg);
        }
    }

    n_array_cfree(&suspkgs);

    if (capreq_is_rpmlib(req))
        return found;             /* do not trace rpmlib() caps */

    if (candidates == NULL) {
        tracef(indent, "%s %s (best=%s)", capreq_stra(req),
               found ? "found" : "not found",
               *best_pkg ? pkg_id(*best_pkg): "none");
    } else {
        tracef(indent, "%s %s (%d candidate(s), best=%s)", capreq_stra(req),
               found ? "found" : "not found",
               n_array_size(candidates),
               *best_pkg ? pkg_id(*best_pkg): "none");
    }

    return found;
}

int i3_pkgdb_match_req(struct i3ctx *ictx, const struct capreq *req)
{
    /* missing epoch in db package is not a problem, usually */
    unsigned ma_flags = ictx->ma_flags | POLDEK_MA_PROMOTE_CAPEPOCH;

    return pkgdb_match_req(ictx->ts->db, req, ma_flags,
                           iset_packages_by_recno(ictx->unset));
}

int i3_is_foreign_req(struct i3ctx *ictx, const struct capreq *req)
{
    struct poldek_ts *ts = ictx->ts;
    struct capreq *anyver;

    if (!ts->getop(ts, POLDEK_OP_IGNORE_FOREIGN_DEPS))
        return 0;

    if (!n_str_eq(pm_get_name(ts->pmctx), "pset"))
        return 0;

    capreq_new_name_a(capreq_name(req), anyver);

    if (pkgset_find_match_packages(ictx->ps, NULL, anyver, NULL, 1))
        return 0;

    /* packages being removed count too */
    return !pkgdb_match_req(ts->db, anyver, ictx->ma_flags, NULL);
}

struct pkg *i3_choose_equiv(struct poldek_ts *ts,
                            const struct pkg *pkg, const struct capreq *cap,
                            tn_array *pkgs, struct pkg *hint)
{
    tn_array *tmp = NULL;
    int n;

    n_assert(pkgs);
    n_assert(n_array_size(pkgs) > 0);

    if (hint == NULL)
        hint = n_array_nth(pkgs, 0);

    /* tests automation */
    if (poldek__is_in_testing_mode()) {
        for (int i=0; i < n_array_size(pkgs); i++) {
            msgn(0, "%%choose %s", pkg_id(n_array_nth(pkgs, i)));
        }
        return hint;
    }

    if (!ts->getop(ts, POLDEK_OP_EQPKG_ASKUSER))
        return hint;

    tmp = n_array_dup(pkgs, (tn_fn_dup)pkg_link);
    n_array_ctl_set_cmpfn(tmp, (tn_fn_cmp)pkg_cmp_name_evr_rev);
    n_array_sort(tmp);

    if (ts->getop(ts, POLDEK_OP_MULTILIB)) {
        int size = n_array_size(tmp);

        //pkgs_array_dump(pkgs, "BEFORE");
        n_array_uniq_ex(tmp, (tn_fn_cmp)pkg_cmp_name_evr);

        /* ops, same packages, different arch -> no choice */
        if (n_array_size(tmp) != size) {
            n_array_free(tmp);
            //DBGF("no choice ");
            //pkgs_array_dump(pkgs, "AFTER");
            return hint;
        }
    }

    n = poldek__choose_equiv(ts, pkg, capreq_stra(cap), tmp, hint);
    if (n < 0)                  /* q or n */
        hint = NULL;
    else
        hint = n_array_nth(tmp, n);

    n_array_free(tmp);
    return hint;
}

struct pkg *i3_choose_provider(struct i3ctx *ictx, const struct pkg *pkg,
                               const struct capreq *req, tn_array *candidates,
                               struct pkg *hint)
{
    const char *strreq = capreq_stra(req);
    struct pkg *chosen;

    if (n_hash_exists(ictx->skipped_reqs, strreq)) {
        msgn(0, _("%s: \"%s\" skipped earlier, set skipped"), pkg_id(pkg),
             strreq);

    } else if ((chosen = i3_choose_equiv(ictx->ts, pkg, req, candidates, hint))) {
        return chosen;

    } else if (poldek__ts_cancelled(ictx->ts)) {
        i3_cancel(ictx);
        return NULL;

    } else {
        n_hash_insert(ictx->skipped_reqs, strreq, NULL);
        if (ictx->ts->getop(ictx->ts, POLDEK_OP_PARTICLE))
            msgn(0, _("%s: \"%s\" left unresolved, set skipped"),
                 pkg_id(pkg), strreq);
        else
            msgn(0, _("%s: \"%s\" left unresolved, nothing installed"),
                 pkg_id(pkg), strreq);
    }

    ictx->skipped = 1;
    i3_stop_processing(ictx, 1);
    return NULL;
}

int i3_is_user_choosable_equiv(struct poldek_ts *ts)
{
    return ts->getop(ts, POLDEK_OP_EQPKG_ASKUSER);
}

struct eval_ctx {
    int          indent;
    struct i3ctx *ictx;
    struct pkg   *pkg;
};

static
int req_cost_cb(const struct capreq *req, tn_array **providers, void *ctxptr)
{
    struct eval_ctx *ctx = ctxptr;
    struct i3ctx *ictx = ctx->ictx;
    struct pkg *pkg = ctx->pkg;
    int indent = ctx->indent;

    /* with/without intersect the providers: installed ones count too */
    if (providers) {
        pkgset_find_match_packages(ictx->ps, pkg, req, providers, 1);
        pkgdb_q_providers(ictx->ts->db, providers, req,
                          iset_packages_by_recno(ictx->unset), 0);
    }

    if (iset_provides(ictx->inset, req)) {
        tracef(indent, "%s %s => iset", pkg_id(pkg), capreq_stra(req));
        return 0;
    }

    if (i3_pkgdb_match_req(ictx, req)) {
        tracef(indent, "%s %s => dbset", pkg_id(pkg), capreq_stra(req));
        return 0;
    }

    /* rpmlib() and the like are there with no package to install */
    if (pkgset_pm_satisfies(ictx->ps, req)) {
        tracef(indent, "%s %s => pm", pkg_id(pkg), capreq_stra(req));
        return 0;
    }

    /* the depsolver's own pick: not a version going away, nor a package
       another version of which is already marked */
    struct pkg *tomark = NULL;
    if (i3_find_req(indent, ictx, pkg, req, &tomark, NULL)) {
        tracef(indent, "%s %s => %s", pkg_id(pkg), capreq_stra(req),
               tomark ? "aset" : "iset");
        return tomark ? 1 : 0;
    }

    return -1;
}

void i3_req_iter_init(struct i3_req_iter *it, int indent, struct i3ctx *ictx,
                      struct pkg *pkg, unsigned itflags)
{
    it->it = pkg_req_iter_new(pkg, itflags);
    it->i3req.origin = NULL;
    it->i3req.req = NULL;
    it->breqs = NULL;
    it->bi = -1;

    struct eval_ctx *ectx = n_malloc(sizeof(*ectx));
    ectx->indent = indent;
    ectx->ictx = ictx;
    ectx->pkg = pkg;

    it->bctx.ctx = ectx;
    it->bctx.req_cost = req_cost_cb;
    it->bctx.pkg_cost = NULL;
}

void i3_req_iter_destroy(struct i3_req_iter *it)
{
    n_free(it->bctx.ctx);
    n_array_cfree(&it->breqs);
    it->bi = -1;
    pkg_req_iter_free(it->it);
}

static
tn_array *eval_boolreq(const struct capreq *req,
                       const struct booldep_eval_ctx *bctx)
{
    const char *expr = req->name;

    struct booldep *dep = booldep_parse_capreq(req);
    if (!dep) {
        logn(LOGERR, "%s: boolean dependency parse error", expr);
        return NULL;
    }

    tn_array *reqs = booldep_eval(dep, bctx);

    struct eval_ctx *ectx = bctx->ctx;
    const char *to = NULL;

    if (reqs == NULL) {
        to = "null (error)";
    } else if (n_array_size(reqs) == 0) {
        to = "None";
    } else {
        int n = 0, bufsize = 1024;
        char *buf = alloca(bufsize);

        for (int i=0; i < n_array_size(reqs); i++) {
            struct capreq *r = n_array_nth(reqs, i);
            n += n_snprintf(&buf[n], bufsize - n, "%s,", capreq_stra(r));
        }
        buf[n-1] = '\0';
        to = buf;
    }

    msgn_i(2, ectx->indent, "%s boolean dependency resolved to %s", expr, to);
    booldep_free(dep);

    return reqs;
}

const struct i3req *i3_req_iter_get(struct i3_req_iter *it)
{
    const struct capreq *req;

    if (it->bi >= 0) {
        req = n_array_nth(it->breqs, it->bi++);
        if (it->bi == n_array_size(it->breqs))
            it->bi = -1;        /* stop iterating current breqs */

        it->i3req.origin = it->borigin;
        it->i3req.req = req;

        return &it->i3req;
    }

    req = pkg_req_iter_get(it->it);
    if (req && booldep_is_boolean_req(req)) {
        n_array_cfree(&it->breqs); /* free if any */
        it->breqs = eval_boolreq(req, &it->bctx);
        if (it->breqs) {
            if (n_array_size(it->breqs) == 0) { /* resolved to none => skip it */
                n_array_cfree(&it->breqs);
            } else {
                it->borigin = req;
                it->bi = 0;     /* enable iterating over breqs */
            }

            return i3_req_iter_get(it);
        }
    }

    if (req == NULL)
        return NULL;

    it->i3req.origin = NULL;
    it->i3req.req = req;

    return &it->i3req;
}

/* booldep_eval() cost callback for the system the transaction leaves: 0 if
   a package that stays or comes in meets req, or rpm itself does, else -1 */
static int present_cost_cb(const struct capreq *req, tn_array **providers,
                           void *ctxptr)
{
    struct eval_ctx *ctx = ctxptr;
    struct i3ctx *ictx = ctx->ictx;
    tn_array *avail, *provs = NULL;

    if ((avail = pkgset_find_providers(ictx->ps, req, 1))) {
        for (int i = 0; i < n_array_size(avail); i++) {
            struct pkg *p = n_array_nth(avail, i);

            if (!i3_is_marked(ictx, p))
                continue;

            if (provs == NULL)
                provs = pkgs_array_new(4);
            n_array_push(provs, pkg_link(p));
        }
        n_array_free(avail);
    }

    pkgdb_q_providers(ictx->ts->db, &provs, req,
                      iset_packages_by_recno(ictx->unset), 0);

    int found = provs != NULL || pkgset_pm_satisfies(ictx->ps, req);
    if (providers && provs) {
        n_array_sort(provs);
        *providers = provs;
    } else {
        n_array_cfree(&provs);
    }

    return found ? 0 : -1;
}

/* the providers present_cost_cb() gives are all there */
static int present_pkg_cost(const struct pkg *pkg, void *ctxptr)
{
    (void)pkg;
    (void)ctxptr;
    return 0;
}

int i3_boolreq_holds(int indent, struct i3ctx *ictx, struct pkg *pkg,
                     const struct capreq *req)
{
    struct eval_ctx ectx = { indent, ictx, pkg };
    struct booldep_eval_ctx bctx = { &ectx, present_cost_cb, present_pkg_cost };
    struct booldep *dep;
    tn_array *conjs;

    if ((dep = booldep_parse_capreq(req)) == NULL) {
        logn(LOGWARN, "%s: boolean dependency parse error", capreq_stra(req));
        return 1;               /* left to rpm */
    }

    /* the new packages' owners of such a path can't be seen: left to rpm */
    if (pkgset_booldep_path_unlisted(ictx->ps, dep)) {
        booldep_free(dep);
        return 1;
    }

    conjs = booldep_eval_providers(dep, &bctx);
    booldep_free(dep);

    if (conjs == NULL)
        return 0;

    n_array_free(conjs);
    return 1;
}

struct unmet_ctx {
    int          indent;
    struct i3ctx *ictx;
    struct pkg   *pkg;
    tn_array     *present;      /* the providers that stay or come in */
};

/* booldep_eval() cost callback for what to install: 0 if a package that
   stays or comes in meets req, or rpm itself does, 1 if one the depsolver
   would install does, else -1; the providers are those packages */
static int unmet_cost_cb(const struct capreq *req, tn_array **providers,
                         void *ctxptr)
{
    struct unmet_ctx *uc = ctxptr;
    struct i3ctx *ictx = uc->ictx;
    tn_array *avail, *provs = NULL;
    int cost = -1;

    if (pkgset_pm_satisfies(ictx->ps, req))
        return 0;               /* met with no package */

    if (pkgdb_q_providers(ictx->ts->db, &provs, req,
                          iset_packages_by_recno(ictx->unset), 0) > 0) {
        cost = 0;
        for (int i = 0; i < n_array_size(provs); i++)
            n_array_push(uc->present, pkg_link(n_array_nth(provs, i)));
    }

    if ((avail = pkgset_find_providers(ictx->ps, req, 1))) {
        for (int i = 0; i < n_array_size(avail); i++) {
            struct pkg *p = n_array_nth(avail, i), *best = NULL;

            if (i3_is_marked(ictx, p)) {
                cost = 0;
                n_array_push(uc->present, pkg_link(p));

            } else {        /* would the depsolver pick it? */
                tn_array *one = pkgs_array_new(1);

                n_array_push(one, pkg_link(p));
                i3_pick_pkg(uc->indent, ictx, uc->pkg, one, &best);
                n_array_free(one);
                if (best == NULL)
                    continue;
                if (cost < 0)
                    cost = 1;
            }

            if (provs == NULL)
                provs = pkgs_array_new(4);
            n_array_push(provs, pkg_link(p));
        }
        n_array_free(avail);
    }

    if (providers && provs) {
        n_array_sort(provs);
        *providers = provs;
    } else {
        n_array_cfree(&provs);
    }

    return cost;
}

static int is_present(const tn_array *present, const struct pkg *pkg)
{
    for (int i = 0; i < n_array_size(present); i++)
        if (n_array_nth(present, i) == pkg)
            return 1;

    return 0;
}

static int has_present(const tn_array *present, const tn_array *pkgs)
{
    for (int i = 0; i < n_array_size(pkgs); i++)
        if (is_present(present, n_array_nth(pkgs, i)))
            return 1;

    return 0;
}

/* unmet_cost_cb() gives the providers there and those the depsolver
   would install */
static int unmet_pkg_cost(const struct pkg *pkg, void *ctxptr)
{
    struct unmet_ctx *uc = ctxptr;

    return is_present(uc->present, pkg) ? 0 : 1;
}

tn_array *i3_boolreq_unmet(int indent, struct i3ctx *ictx, struct pkg *pkg,
                           const struct capreq *req)
{
    struct unmet_ctx uc = { indent, ictx, pkg, NULL };
    struct booldep_eval_ctx bctx = { &uc, unmet_cost_cb, unmet_pkg_cost };
    struct booldep *dep;
    tn_array *conjs, *unmet = NULL;

    if ((dep = booldep_parse_capreq(req)) == NULL)
        return NULL;

    uc.present = n_array_new(16, (tn_fn_free)pkg_free, NULL);
    if ((conjs = booldep_eval_providers(dep, &bctx))) {
        unmet = n_array_new(4, (tn_fn_free)n_array_free, NULL);
        for (int i = 0; i < n_array_size(conjs); i++) {
            tn_array *pkgs = n_array_nth(conjs, i);

            /* a part none of whose packages is there needs one installed */
            if (n_array_size(pkgs) > 0 && !has_present(uc.present, pkgs))
                n_array_push(unmet, n_ref(pkgs));
        }
        n_array_free(conjs);
    }

    n_array_free(uc.present);
    booldep_free(dep);
    return unmet;
}
