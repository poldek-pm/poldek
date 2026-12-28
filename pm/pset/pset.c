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

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/param.h>          /* for PATH_MAX */
#include <sys/ioctl.h>
#include <stdio.h>

#include <trurl/nassert.h>
#include <trurl/narray.h>
#include <trurl/nstr.h>
#include <trurl/nmalloc.h>
#include <trurl/n_snprintf.h>


#include "vfile/vfile.h"
#include "vfile/p_open.h"
#include "sigint/sigint.h"
#include "i18n.h"

#include "depdirs.h"
#include "misc.h"
#include "log.h"
#include "pkg.h"
#include "capreq.h"
#include "pkgdir/pkgdir.h"
#include "pkgdir/source.h"
#include "pm_pset.h"
#include "pkgset.h"


#define IMMUTABLE_REMOTESRC (1 << 0)
#define AUTODIRDEP          (1 << 2)

struct pm_pset {
    struct pm_ctx *rpm;         /* keeps rpm configured, see pm_pset_init() */
    char      *cmd;             /* updates the destination, --pmcmd */
    tn_hash   *cnf;
    tn_array  *sources;
    tn_array  *dbdirs;          /* hold the packages of pm_pset_db_to_pkgdir() */
    unsigned  flags;
};


struct pm_psetdb {
    struct poldek_ts *ts;
    struct pkgset    *ps;
    char             *tsdir;       /* transaction temp directory */
    tn_array         *tsfiles;     /* files made in tsdir */
    tn_array         *pkgs_added;
    tn_array         *files_added;   /* struct pkgfile[] */
    tn_array         *files_removed; /* struct pkgfile[] */
    int              _recno;
    struct pm_pset   *pm;
};

/* a package file added to or removed from a destination directory */
struct pkgfile {
    struct pkgdir *pkgdir;
    char          path[];
};

static struct pkgfile *pkgfile_new(struct pkgdir *pkgdir, const char *path)
{
    size_t len = strlen(path) + 1;
    struct pkgfile *pf = n_malloc(sizeof(*pf) + len);

    pf->pkgdir = pkgdir;
    memcpy(pf->path, path, len);
    return pf;
}

static int remove_packages(struct pm_psetdb *db, const tn_array *pkgs);
static int commit(struct pm_psetdb *db, struct poldek_ts *ts);

void *pm_pset_init(void)
{
    struct pm_pset *pm;
    struct pm_ctx *rpm;

    /* pset copies rpm packages: reading their headers and scoring their
       archs goes through librpm, which needs rpm's configuration */
    if ((rpm = pm_new("rpm")) == NULL)
        return NULL;

    pm = n_malloc(sizeof(*pm));
    pm->rpm = rpm;
    pm->cmd = NULL;
    pm->cnf = n_hash_new(16, NULL);
    pm->sources = n_array_new(4, (tn_fn_free)source_free,
                              (tn_fn_cmp)source_cmp);
    pm->dbdirs = n_array_new(4, (tn_fn_free)pkgdir_free, NULL);
    pm->flags = 0;

    return pm;
}

void pm_pset_destroy(void *pm_pset)
{
    struct pm_pset *pm = pm_pset;

    pm_free(pm->rpm);
    n_cfree(&pm->cmd);
    n_hash_free(pm->cnf);
    n_array_free(pm->sources);
    n_array_free(pm->dbdirs);

    memset(pm, 0, sizeof(*pm));
    free(pm);
}


/* CMD, or a bare name found in PATH, as rpm's --pmcmd */
static char *command_path(const char *cmd)
{
    char path[PATH_MAX];

    if (*cmd == '/' || access(cmd, X_OK) == 0)
        return n_strdup(cmd);

    if (!vf_find_external_command(path, sizeof(path), cmd, NULL))
        return n_strdup(cmd);   /* p_open() says it is not there */

    return n_strdup(path);
}

int pm_pset_configure(void *pm_pset, const char *key, void *val)
{
    struct pm_pset *pm = pm_pset;

    if (n_str_eq(key, "source")) {
        struct source *src = val;
        n_array_push(pm->sources, source_link(src));

        if (source_is_remote(src))
            pm->flags |= IMMUTABLE_REMOTESRC;

    } else if (n_str_eq(key, "autodirdep")) {
        pm->flags |= AUTODIRDEP;

    } else if (n_str_eq(key, "command")) {
        n_cfree(&pm->cmd);
        if (val)
            pm->cmd = command_path(val);
    }

    return 1;
}

int pm_pset_satisfies(void *pm_pset, const struct capreq *req)
{
    pm_pset = pm_pset;
    if (capreq_is_rpmlib(req))
        return 1;

    return 0;
}

/* the loaded packages of destination directory SRC */
static struct pkgdir *load_source(struct source *src, unsigned ldflags)
{
    struct pkgdir *dir;

    /* its cached index may be stale, by the last transaction too */
    if (source_is_remote(src) && !source_update(src, PKGSOURCE_UPAUTOA)) {
        logn(LOGERR, _("%s: update failed"), source_idstr(src));
        return NULL;
    }

    if ((dir = pkgdir_srcopen(src, 0)) == NULL) {
        if (!source_is_type(src, "dir") && util__isdir(src->path)) {
            logn(LOGNOTICE, _("trying to scan directory %s..."), src->path);
            source_set_type(src, "dir");
            dir = pkgdir_srcopen(src, 0);
        }
    }

    if (dir == NULL)
        return NULL;

    if (!pkgdir_load(dir, NULL, ldflags)) {
        pkgdir_free(dir);
        return NULL;
    }

    return dir;
}

static int setup_source(const struct pm_pset *pm,
                        struct pkgset *ps, struct source *src)
{
    struct pkgdir *dir;

    dir = load_source(src, (pm->flags & AUTODIRDEP) ? PKGDIR_LD_DIRINDEX : 0);
    if (dir == NULL)
        return 0;

    if (!pkgset_add_pkgdir(ps, dir)) {
        logn(LOGERR, _("%s: failed to add to pkgset..."), source_idstr(src));
        pkgdir_free(dir);
        return 0;
    }
    return 1;
}


void *pm_pset_opendb(void *pm_pset, void *dbh,
                     const char *rootdir, const char *dbpath,
                     mode_t mode, tn_hash *kw)
{
    struct pm_pset *pm = pm_pset;
    struct pm_psetdb *db = dbh;
    struct pkgset *ps;
    int i, iserr = 0, recno;

    rootdir = rootdir; dbpath = dbpath; mode = mode;

    if (db)
        return db;

    n_assert(n_hash_exists(kw, "source") == 0);      /* use pm_configure() */

    if (n_array_size(pm->sources) == 0) {
        logn(LOGERR,
             _("Could not open 'pset' database: missing source parameter"));
        return NULL;
    }

    if ((ps = pkgset_new(NULL)) == NULL)
        return NULL;

    for (i=0; i < n_array_size(pm->sources); i++) {
        struct source *src = n_array_nth(pm->sources, i);
        if (!setup_source(pm, ps, src))
            iserr = 1;
    }

    if (iserr) {
        logn(LOGERR, _("no packages loaded"));
        pkgset_free(ps);
        return NULL;
    }

    recno = 1;
    for (i=0; i < n_array_size(ps->pkgs); i++) {
        struct pkg *pkg = n_array_nth(ps->pkgs, i);
        pkg->recno = recno++;
    }

    /* pkgset_setup(ps, PSET_VRFY_MERCY); */
    db = n_calloc(1, sizeof(*db));
    db->ts = NULL;
    db->ps = ps;
    db->pkgs_added = pkgs_array_new(32);
    db->files_added = n_array_new(32, free, NULL);
    db->files_removed = n_array_new(32, free, NULL);
    db->tsfiles = n_array_new(32, free, NULL);
    db->tsdir = NULL;
    db->_recno = recno;
    db->pm = pm;
    return db;
}

void pm_pset_closedb(void *dbh)
{
    dbh = dbh;
    return;
}

void pm_pset_freedb(void *dbh)
{
    struct pm_psetdb *db = dbh;

    if (db == NULL)
        return;

    if (db->ps)
        pkgset_free(db->ps);

    if (db->pkgs_added) {       /* clean our recno's */
        int i;
        for (i=0; i < n_array_size(db->pkgs_added); i++) {
            struct pkg *pkg = n_array_nth(db->pkgs_added, i);
            pkg->recno = 0;
        }
        n_array_free(db->pkgs_added);
    }

    if (db->tsdir) {     /* remove transaction directory */
        int i;
        for (i=0; i < n_array_size(db->tsfiles); i++) {
            char *path = n_array_nth(db->tsfiles, i);
            DBGF("unlink %s\n", path);
            unlink(path);
        }
        rmdir(db->tsdir);
        n_free(db->tsdir);
    }

    n_array_free(db->tsfiles);
    n_array_free(db->files_added);
    n_array_free(db->files_removed);
    memset(db, 0, sizeof(*db));
    free(db);
}


/* remember! don't touch any member */
struct psetdb_it {
    int                  tag;
    int                  i;
    struct pm_dbrec      dbrec;
    tn_array             *pkgs;
};


static
int psetdb_it_init(struct pm_psetdb *db, struct psetdb_it *it,
                   int tag, const char *arg)
{
    int pstag = 0;

    switch (tag) {
        case PMTAG_RECNO:
            pstag = PS_SEARCH_RECNO;
            break;

        case PMTAG_NAME:
            pstag = PS_SEARCH_NAME;
            break;

        case PMTAG_FILE:
        case PMTAG_DIRNAME:
            pstag = PS_SEARCH_FILE;
            break;

        case PMTAG_CAP:
            pstag = PS_SEARCH_CAP;
            break;

        case PMTAG_REQ:
            pstag = PS_SEARCH_REQ;
            break;

        case PMTAG_CNFL:
            pstag = PS_SEARCH_CNFL;
            break;

        case PMTAG_OBSL:
            pstag = PS_SEARCH_OBSL;
            break;

        default:
            n_assert(0);
    }

    it->i = 0;
    it->tag = tag;
    it->pkgs = pkgset_search(db->ps, pstag, arg);
    return it->pkgs ? n_array_size(it->pkgs) : 0;
}

static
void psetdb_it_destroy(struct psetdb_it *it)
{
    if (it->pkgs)
        n_array_free(it->pkgs);
}


static
const struct pm_dbrec *psetdb_it_get(struct psetdb_it *it)
{
    struct pkg *pkg;

    if (it->pkgs == NULL)
        return NULL;

    if (it->i == n_array_size(it->pkgs))
        return NULL;

    pkg = n_array_nth(it->pkgs, it->i++);
    it->dbrec.hdr = pkg;
    it->dbrec.recno = pkg->recno;
    return &it->dbrec;
}


static
int psetdb_it_get_count(struct psetdb_it *it)
{
    if (it->pkgs)
        return n_array_size(it->pkgs);
    return 0;
}

static
int pm_pset_db_it_get_count(struct pkgdb_it *it)
{
    return psetdb_it_get_count(it->_it);
}

static
const struct pm_dbrec *pm_pset_db_it_get(struct pkgdb_it *it)
{
    return psetdb_it_get(it->_it);
}


void pm_pset_db_it_destroy(struct pkgdb_it *it)
{
    psetdb_it_destroy(it->_it);
    n_free(it->_it);
    it->_it = NULL;
}


int pm_pset_db_reqnames(void *dbh, tn_hash *names)
{
    struct pm_psetdb *db = dbh;

    pkgset_reqnames(db->ps, names);
    return 1;
}

int pm_pset_db_it_init(struct pkgdb_it *it, int tag, const char *arg)
{
    struct psetdb_it *psit;

    psit = n_malloc(sizeof(*psit));
    psetdb_it_init(it->_db->dbh, psit, tag, arg);
    it->_it = psit;
    it->_get = pm_pset_db_it_get;
    it->_get_count = pm_pset_db_it_get_count;
    it->_destroy = pm_pset_db_it_destroy;
    return 1;
}



int pm_pset_hdr_nevr(void *h, const char **name, int32_t *epoch,
                     const char **ver, const char **rel,
                     const char **arch, uint32_t *color)
{
    struct pkg *pkg = h;

    *name = pkg->name;
    *epoch = pkg->epoch;
    *ver = pkg->ver;
    *rel = pkg->rel;

    if (arch)
        *arch = (char*)pkg_arch(pkg);

    if (color)
        *color = pkg->color;

    return 1;
}

void *pm_pset_hdr_link(void *h)
{
    struct pkg *pkg = h;
    return pkg_link(pkg);
}

void pm_pset_hdr_free(void *h)
{
    struct pkg *pkg = h;
    pkg_free(pkg);
}

struct pkg *pm_pset_ldhdr(tn_alloc *na, void *hdr, const char *fname,
                          unsigned fsize, unsigned ldflags)
{
    struct pkg *pkg = hdr;
    na = na; fname = fname; fsize = fsize; ldflags = ldflags;
    return pkg_link(pkg);

}

tn_array *pm_pset_ldhdr_capreqs(tn_array *arr, void *hdr, int crtype)
{
    tn_tuple *crs = NULL;
    struct pkg *pkg = hdr;
    int i;

    switch (crtype) {
        case PMCAP_CAP:
            crs = pkg->caps;
            break;

        case PMCAP_REQ:
            crs = pkg->reqs;
            break;

        case PMCAP_CNFL:
        case PMCAP_OBSL:
            crs = pkg->cnfls;
            break;

        default:
            n_die("%d: unknown type (internal error)", crtype);
    }

    /* an rpm header has it in Provides; caps do not hold it */
    if (crtype == PMCAP_CAP) {
        struct capreq *selfcap = capreq_new(NULL, pkg->name, pkg->epoch,
                                            pkg->ver, pkg->rel, REL_EQ, 0);
        if (selfcap)
            n_array_push(arr, selfcap);
    }

    if (crs == NULL)
        return crtype == PMCAP_CAP && n_array_size(arr) ? arr : NULL;

    for (i=0; i < n_tuple_size(crs); i++) {
        struct capreq *cr = n_tuple_nth(crs, i);
        switch (crtype) {
            case PMCAP_CAP:
            case PMCAP_REQ:
                n_array_push(arr, capreq_clone(NULL, cr));
                break;

            case PMCAP_CNFL:
                if (!capreq_is_obsl(cr))
                    n_array_push(arr, capreq_clone(NULL, cr));
                break;

            case PMCAP_OBSL:
                if (capreq_is_obsl(cr))
                    n_array_push(arr, capreq_clone(NULL, cr));
                break;
        }
    }

    return arr;
}

static char *mktsdir(const char *cachedir)
{
    char tsdir[PATH_MAX];
    n_snprintf(tsdir, sizeof(tsdir), "%s/tsXXXXXX", cachedir);

#ifdef HAVE_MKDTEMP
    if (mkdtemp(tsdir) == NULL) {
        logn(LOGERR, "mkdtemp %s: %m", tsdir);
        return NULL;
    }
#else
#error "mkdtemp is needed"
#endif

    return n_strdup(tsdir);
}

static int do_pkgtslink(struct pm_psetdb *db, const char *cachedir,
                        struct pkg *pkg, const char *pkgpath,
                        struct pkgdir *pkgdir)
{
    char tspath[PATH_MAX];

    if (db->tsdir == NULL) {
        if ((db->tsdir = mktsdir(cachedir)) == NULL)
            return 0;
    }
    n_snprintf(tspath, sizeof(tspath), "%s/%s", db->tsdir, n_basenam(pkgpath));

    if (pkg_file_url_type(pkg) == VFURL_PATH) {
        if (symlink(pkgpath, tspath) != 0) {
            logn(LOGERR, "%s: symlink failed: %m", pkgpath);
            return 0;
        }
    } else {
        if (link(pkgpath, tspath) != 0) {
            if (!poldek_util_copy_file(pkgpath, tspath))
                return 0;
        }
    }

    n_array_push(db->files_added, pkgfile_new(pkgdir, tspath));
    n_array_push(db->tsfiles, n_strdup(tspath));
    return 1;
}

static int is_immutable(struct pm_pset *pm, struct poldek_ts *ts,
                        const char *oplabel)
{
    char reason[64];
    int n = 0;

    if (ts->getop(ts, POLDEK_OP_RPMTEST))   /* -tt changes nothing */
        return 0;

    /* a remote destination is updated by the command */
    if ((pm->flags & IMMUTABLE_REMOTESRC) && pm->cmd == NULL)
        n += n_snprintf(&reason[n], sizeof(reason) - n, "remote source");

    if (n > 0) {
        logn(LOGERR, "'pset' database is immutable (%s), %s refused",
             reason, oplabel);
        logn(LOGNOTICE, _("use --pmcmd to update a remote destination"));
    }
    return n;
}

/* the destination directory holding pkg, NULL if none */
static struct pkgdir *pkgdir_of(struct pm_psetdb *db, const struct pkg *pkg,
                                struct pkg **found)
{
    int i;

    for (i=0; i < n_array_size(db->ps->pkgdirs); i++) {
        struct pkgdir *dir = n_array_nth(db->ps->pkgdirs, i);
        struct pkg *p = n_array_bsearch(dir->pkgs, pkg);

        if (p) {
            if (found)
                *found = p;
            return dir;
        }
    }
    return NULL;
}

static int has_arch(const struct pkgdir *dir, const char *arch)
{
    int i;

    for (i=0; i < n_array_size(dir->pkgs); i++) {
        struct pkg *p = n_array_nth(dir->pkgs, i);
        if (n_str_eq(pkg_arch(p), arch))
            return 1;
    }
    return 0;
}

/* the only directory holding one of pkgs (of arch, unless NULL); *n: how
   many hold one */
static struct pkgdir *dir_holding(struct pm_psetdb *db, const tn_array *pkgs,
                                  const char *arch, int *n)
{
    struct pkgdir *dir = NULL;
    int i, j;

    *n = 0;
    for (i=0; i < n_array_size(db->ps->pkgdirs); i++) {
        struct pkgdir *d = n_array_nth(db->ps->pkgdirs, i);

        for (j=0; j < n_array_size(pkgs); j++) {
            struct pkg *p = n_array_nth(pkgs, j);

            if (arch && n_str_ne(pkg_arch(p), arch))
                continue;

            if (n_array_bsearch(d->pkgs, p)) {
                dir = d;
                (*n)++;
                break;
            }
        }
    }

    return *n == 1 ? dir : NULL;
}

/* the directory of the destination pkg goes to: the only one, the one
   with a package of that name (and arch, if more have one), or else the
   only one with packages of its arch */
static struct pkgdir *choose_pkgdir(struct pm_psetdb *db, const struct pkg *pkg)
{
    struct pkgdir *dir = NULL;
    tn_array *pkgs;
    int i, n = 0, nname = 0, narch = 0;

    if (n_array_size(db->ps->pkgdirs) == 1)
        return n_array_nth(db->ps->pkgdirs, 0);

    /* where its name is; of its arch, if in more directories */
    pkgs = pkgset_search(db->ps, PS_SEARCH_NAME, pkg->name);
    if (pkgs) {
        dir = dir_holding(db, pkgs, NULL, &nname);
        if (nname > 1)
            dir = dir_holding(db, pkgs, pkg_arch(pkg), &narch);
        n_array_free(pkgs);
    }

    if (dir)
        return dir;

    /* a new name, or a new arch of one: where its arch is */
    if (nname == 0 || narch == 0) {
        for (i=0; i < n_array_size(db->ps->pkgdirs); i++) {
            struct pkgdir *d = n_array_nth(db->ps->pkgdirs, i);

            if (has_arch(d, pkg_arch(pkg))) {
                dir = d;
                n++;
            }
        }
        if (n == 1)
            return dir;
    }

    logn(LOGERR, _("%s: no single destination directory for it"), pkg_id(pkg));
    return NULL;
}

int pm_pset_packages_install(struct pkgdb *pdb, const tn_array *pkgs,
                             const tn_array *pkgs_toremove,
                             struct poldek_ts *ts)
{
    struct pm_psetdb *db = pdb->dbh;
    struct pkgdir **dirs;
    char path[PATH_MAX];
    int i;

    n_assert(!ts->getop(ts, POLDEK_OP_TEST) || ts->getop(ts, POLDEK_OP_RPMTEST));
    if (is_immutable(db->pm, ts, "installation"))
        return 0;

    /* before the removal, it may take the package telling the directory */
    dirs = alloca(sizeof(*dirs) * (n_array_size(pkgs) + 1));
    for (i=0; i < n_array_size(pkgs); i++) {
        dirs[i] = choose_pkgdir(db, n_array_nth(pkgs, i));
        if (dirs[i] == NULL)
            return 0;
    }

    remove_packages(db, pkgs_toremove);

    for (i=0; i < n_array_size(pkgs); i++) {
        struct pkg *tmp, *pkg = n_array_nth(pkgs, i);
        struct pkgdir *pkgdir = dirs[i];

        if (!pkg_localpath(pkg, path, sizeof(path), ts->cachedir))
            continue;

        tmp = n_array_bsearch(pkgdir->pkgs, pkg);

        DBGF("in %p(%p) %s\n", pkg, tmp, pkg_id(pkg));
        if (pkg->recno > 0)
            logn(LOGERR, _("%s: recno is set, should not happen"), pkg_id(pkg));

        pkgset_add_package(db->ps, pkg);
        pkgdir_add_package(pkgdir, pkg);
        pkg->recno = db->_recno++;
        n_array_push(db->pkgs_added, pkg_link(pkg));

        tmp = n_array_bsearch(pkgdir->pkgs, pkg);
        DBGF("after in %p(%p) %s\n", pkg, tmp, pkg_id(pkg));

        if (ts->getop(ts, POLDEK_OP_JUSTDB))
            n_array_push(db->files_added, pkgfile_new(pkgdir, path));

        else if (!do_pkgtslink(db, ts->cachedir, pkg, path, pkgdir))
            return 0;

        msgn(2, _("Copying %s to %s"), path, pkgdir->path);
    }

    /* -tt: no commit follows */
    if (ts->getop(ts, POLDEK_OP_RPMTEST))
        return commit(db, ts);

    return 1;
}

int pm_pset_packages_uninstall(struct pkgdb *pdb, const tn_array *pkgs,
                               struct poldek_ts *ts)
{
    struct pm_psetdb *db = pdb->dbh;

    n_assert(!ts->getop(ts, POLDEK_OP_TEST) || ts->getop(ts, POLDEK_OP_RPMTEST));
    if (is_immutable(db->pm, ts, "removal"))
        return 0;

    if (!remove_packages(db, pkgs))
        return 0;

    if (ts->getop(ts, POLDEK_OP_RPMTEST))
        return commit(db, ts);

    return 1;
}

static int remove_packages(struct pm_psetdb *db, const tn_array *pkgs)
{
    char path[PATH_MAX];
    int i;

    for (i=0; i < n_array_size(pkgs); i++) {
        struct pkg *pkg = n_array_nth(pkgs, i);

        if (pkg_path(pkg, path, sizeof(path))) {
            struct pkg *tmp = NULL;
            struct pkgdir *pkgdir = pkgdir_of(db, pkg, &tmp);

            if (pkgdir == NULL) {
                logn(LOGERR, "%s: not found, should not happen", pkg_id(pkg));
                n_assert(0);
            }

            tmp->recno = 0;
            pkgset_remove_package(db->ps, tmp);
            pkgdir_remove_package(pkgdir, tmp);

            DBGF("un %p(%p) %s\n", pkg, tmp, pkg_id(pkg));
            n_array_push(db->files_removed, pkgfile_new(pkgdir, path));
            msgn(2, _("Removing %s"), path);
        }
    }
    return 1;
}

void pm_pset_tx_begin(void *dbh, struct poldek_ts *ts)
{
    struct pm_psetdb *db = dbh;

    n_assert(db->ts == NULL);
    db->ts = ts;
}


/* true if the transaction changes dir */
static int is_touched(struct pm_psetdb *db, const struct pkgdir *dir)
{
    int i;

    for (i=0; i < n_array_size(db->files_removed); i++) {
        struct pkgfile *pf = n_array_nth(db->files_removed, i);
        if (pf->pkgdir == dir)
            return 1;
    }

    for (i=0; i < n_array_size(db->files_added); i++) {
        struct pkgfile *pf = n_array_nth(db->files_added, i);
        if (pf->pkgdir == dir)
            return 1;
    }

    return 0;
}

/* the _macros of the destination's [source] section */
static void write_macros(FILE *f, const struct source *src)
{
    tn_array *names;
    int i;

    if (src == NULL || src->macros == NULL)
        return;

    names = n_hash_keys(src->macros);
    n_array_sort(names);
    for (i=0; i < n_array_size(names); i++) {
        const char *name = n_array_nth(names, i);
        fprintf(f, "macro %s %s\n", name, (char *)n_hash_get(src->macros, name));
    }
    n_array_free(names);
}

static int write_manifest(struct pm_psetdb *db, struct poldek_ts *ts,
                          const char *path)
{
    FILE *f;
    int i;

    f = fopen(path, "w");
    if (f == NULL) {
        logn(LOGERR, "%s: %m", path);
        return 0;
    }

    for (i=0; i < n_array_size(db->ps->pkgdirs); i++) {
        struct pkgdir *dir = n_array_nth(db->ps->pkgdirs, i);
        if (is_touched(db, dir)) {
            fprintf(f, "dest %s %s\n", dir->type, dir->path);
            write_macros(f, dir->src);
        }
    }

    if (ts->getop(ts, POLDEK_OP_JUSTDB))
        fprintf(f, "op justdb\n");

    if (ts->getop(ts, POLDEK_OP_RPMTEST))
        fprintf(f, "op test\n");

    for (i=0; i < n_array_size(db->files_removed); i++) {
        struct pkgfile *pf = n_array_nth(db->files_removed, i);
        const char *name = n_basenam(pf->path);

        fprintf(f, "rm %s %s\n", name, pf->pkgdir->path);
    }

    for (i=0; i < n_array_size(db->files_added); i++) {
        struct pkgfile *pf = n_array_nth(db->files_added, i);
        const char *name = n_basenam(pf->path);

        fprintf(f, "add %s %s\n", name, pf->pkgdir->path);
    }

    if (fclose(f) != 0) {
        logn(LOGERR, "%s: %m", path);
        return 0;
    }

    return 1;
}

/* CMD TSDIR; false if it could not be run or failed */
static int exec_command(struct pm_psetdb *db)
{
    struct p_open_st pst;
    char *argv[3];
    int ec;

    argv[0] = n_basenam(db->pm->cmd);
    argv[1] = db->tsdir;
    argv[2] = NULL;

    msg(1, _("Running %s %s\n"), db->pm->cmd, db->tsdir);

    p_st_init(&pst);
    if (p_open(&pst, 0, db->pm->cmd, argv) == NULL) {
        logn(LOGERR, "%s", pst.errmsg ? pst.errmsg : db->pm->cmd);
        p_st_destroy(&pst);
        return 0;
    }

    poldek__relay_output(&pst, 1, n_basenam(db->pm->cmd), RELAY_SIGINT_NONE);

    ec = p_close(&pst);
    if (ec != 0) {
        if (pst.errmsg)
            logn(LOGERR, "%s", pst.errmsg);
        else
            logn(LOGERR, _("%s exited with %d"), db->pm->cmd, ec);
    }
    p_st_destroy(&pst);

    return ec == 0;
}

/* CMD TSDIR: TSDIR holds the packages to add and the manifest */
static int run_command(struct pm_psetdb *db, struct poldek_ts *ts)
{
    char path[PATH_MAX];
    int rc;

    if (db->tsdir == NULL)      /* --justdb links no package */
        db->tsdir = mktsdir(ts->cachedir);

    if (db->tsdir == NULL)
        return 0;

    n_snprintf(path, sizeof(path), "%s/manifest", db->tsdir);
    n_array_push(db->tsfiles, n_strdup(path));
    rc = write_manifest(db, ts, path) && exec_command(db);

    if (!rc) {                  /* keep tsdir for a look */
        logn(LOGERR, _("transaction left in %s"), db->tsdir);
        n_cfree(&db->tsdir);
    }

    return rc;
}

static int save_pkgdirs(struct pm_psetdb *db, struct poldek_ts *ts)
{
    int i, rc = 1;

    for (i=0; i < n_array_size(db->ps->pkgdirs); i++) {
        struct pkgdir *dir = n_array_nth(db->ps->pkgdirs, i);

        if (!is_touched(db, dir))
            continue;

        if (pkgdir_type_info(dir->type) & PKGDIR_CAP_SAVEABLE) {
            if (!pkgdir_save(dir, 0))
                rc = 0;

        } else if (ts->getop(ts, POLDEK_OP_JUSTDB)) {
            logn(LOGWARN, "--justdb makes no sense for non-db repository");
        }
    }

    return rc;
}

/* TODO: transaction like behaviour */
int pm_pset_tx_commit(void *dbh)
{
    struct pm_psetdb *db = dbh;
    struct poldek_ts *ts = db->ts;

    n_assert(db->ts);
    db->ts = NULL;

    return commit(db, ts);
}

/* applies the transaction; -tt (rpm's --test) only tells what it would do */
static int commit(struct pm_psetdb *db, struct poldek_ts *ts)
{
    char dstpath[PATH_MAX];
    int i, rc = 1, nchanges;
    int nochange = ts->getop_v(ts, POLDEK_OP_JUSTDB, POLDEK_OP_RPMTEST, 0);

    nchanges = n_array_size(db->files_removed) + n_array_size(db->files_added);
    if (nchanges == 0)
        return 1;

    nchanges = 0;               /* count real made changes */

    if (db->pm->cmd)
        return run_command(db, ts);

    for (i=0; i < n_array_size(db->files_removed); i++) {
        struct pkgfile *pf = n_array_nth(db->files_removed, i);
        const char *path = pf->path;

        msgn_f(0, "%%add %s", n_basenam(path));
        msgn_f(0, "%%rm %s\n", path);
        msgn_tty(1, "rm %s\n", path);

        if (!nochange) {
            if (unlink(path) != 0) {
                logn(LOGERR, _("%s: unlink failed: %m"), path);
                rc = 0;
                break;
            }
        }
        nchanges++;
    }

    if (rc) {
        for (i=0; i < n_array_size(db->files_added); i++) {
            struct pkgfile *pf = n_array_nth(db->files_added, i);
            const char *path = pf->path;
            int n;

            n = n_snprintf(dstpath, sizeof(dstpath), "%s", pf->pkgdir->path);
            n_snprintf(&dstpath[n], sizeof(dstpath) - n, "%s%s",
                       dstpath[n-1] == '/' ? "":"/", n_basenam(path));

            msgn_f(0, "%%del %s", n_basenam(path));
            msgn_f(0, "%%cp %s %s\n", path, dstpath);
            msgn_tty(1, "cp %s %s\n", n_basenam(path), dstpath);

            if (!nochange) {
                if (!poldek_util_copy_file(path, dstpath)) {
                    rc = 0;
                    break;
                }
                unlink(path);
            }
            nchanges++;
        }
    }

    if (nchanges == 0 || !rc || ts->getop(ts, POLDEK_OP_RPMTEST))
        return rc;

    return save_pkgdirs(db, ts);
}


struct pkgdir *pm_pset_db_to_pkgdir(void *pm_pset, const char *rootdir,
                                    const char *dbpath, unsigned pkgdir_ldflags,
                                    tn_hash *kw)
{
    struct pm_pset *pm = pm_pset;
    struct pkgdir *dir = NULL;
    int i;

    rootdir = rootdir; dbpath = dbpath;

    n_assert(n_hash_exists(kw, "source") == 0); /* use pm_configure() */

    if (n_array_size(pm->sources) == 0) {
        logn(LOGERR,
             _("Could not open 'pset' database: missing source"));
        return NULL;
    }

    /* the packages of the other directories go to the first one's */
    for (i=0; i < n_array_size(pm->sources); i++) {
        struct pkgdir *d = load_source(n_array_nth(pm->sources, i), pkgdir_ldflags);

        if (d == NULL) {
            if (dir)
                pkgdir_free(dir);
            return NULL;
        }

        if (dir == NULL) {
            dir = d;
            continue;
        }

        pkgdir_add_packages(dir, d->pkgs);
        n_array_push(pm->dbdirs, d);
    }

    n_array_sort(dir->pkgs);
    return dir;
}
