NULL =

AUTOMAKE_OPTIONS =
ACLOCAL_AMFLAGS = -I m4

TRURL_DIR = @TRURL_DIR@
TNDB_DIR = @TNDB_DIR@

CLI=cli
SUBDIRS   = po doc $(TRURL_DIR) $(TNDB_DIR) sigint vfile conf pkgdir \
            pm install3 . $(CLI) tests
DIST_SUBDIRS = $(SUBDIRS)

# disabled obsoleted python bindings
# DIST_SUBDIRS += python

AM_CPPFLAGS = @TRURL_INCLUDE@ @TNDB_INCLUDE@
AM_CFLAGS = @AM_CFLAGS@

POD2MAN   = @POD2MAN@

libVERINFO         = 5:1:0
lib_LTLIBRARIES    = libpoldek.la
# unit tests link the objects directly: -fvisibility=hidden keeps the
# internals they exercise out of libpoldek.so
noinst_LTLIBRARIES = libpoldek_core.la

libpoldek_la_LDFLAGS = -version-info $(libVERINFO)
libpoldek_la_SOURCES =
libpoldek_la_LIBADD = libpoldek_core.la

libpoldek_core_la_SOURCES = \
	  compiler.h	\
	  log.c log.h	   \
	  poldek_term.c poldek_term.h	\
	  minfo.c			\
	  misc.c misc.h			\
	  pm_hooks.c pm_hooks.h		\
	  pkgmisc.c pkgmisc.h		\
	  depdirs.c depdirs.h   	\
	  pkg.c pkgiter.c pkg.h pkg_intern.h \
	  pkgcmp.c pkgcmp.h		\
	  pkgu.c pkgu.h        		\
	  pkgfl.c pkgfl.h		\
	  fileindex.c fileindex.h	\
	  capreqidx.c capreqidx.h	\
	  capreq.c capreq.h capreq_intern.h \
	  pkgset-load.c    	        \
	  pkgset.c pkgset.h 		\
	  pkgset-req.c			\
	  pkgset-dep.c			\
	  pkgset-order.c    		\
	  pkgset-graph.c    		\
	  pkguniq.c			\
	  arg_packages.c arg_packages.h	\
	  conf.c conf.h			\
	  reposd.c reposd.h		\
	  repo-dnf.c repo_intern.h	\
	  conf_intern.h conf_sections.c \
	  pkgroup.c pkgroup.h	\
	  pkgscore.c		\
	  pkgfetch.c            \
	  pkgmark.c             \
	  i18n.h 		\
	  ask.c                 \
	  install-dist.c        \
	  upgrade-dist.c        \
	  uninstall.c           \
	  lib_init.c            \
	  lib_pkgset.c          \
	  poldek_ts.c poldek_ts.h \
	  ts_summary.c          \
	  poldek_intern.h \
	  pkg_ver_cmp.h \
	  thread.c thread.h \
	  symtab.c symtab.h \
	  booldep_parse.c booldep_eval.c booldep.h

pkgincludedir = $(includedir)/poldek

# one line to easy get them by external script
libHEADERS = poldek.h poldek_ts.h pkg.h pkgcmp.h capreq.h pkgu.h pkgmisc.h arg_packages.h poldek_util.h poldek_term.h log.h pm/pm.h pkgdir/pkgdir.h pkgdir/source.h sigint/sigint.h conf.h pkgfl.h reposd.h

nobase_pkginclude_HEADERS = $(libHEADERS)


libpoldek_core_la_LIBADD = \
			sigint/libsigint.la  \
			pkgdir/libpkgdir.la  \
			install3/libinstall3.la \
			pm/libpm.la    \
			vfile/libvfile.la

LDADD_              = @INTLLIBS@

vfscriptsdir = $(PKGLIBDIR)

vfscripts_SCRIPTS = scripts/vfcompr scripts/vfsmb scripts/poldekuser-setup.sh \
		    scripts/pset-pm.sh

EXTRA_DIST = \
	     $(vfscripts_SCRIPTS) \
	     Makefile.extra \
	     tests/cppcheck/cppcheck.sh \
	     tests/cppcheck/trurl/nassert.h \
	     tests/cppcheck/trurl/ndie.h \
	     poldek.spec \
	     package-set.sample \
	     m4/codeset.m4 m4/gettext.m4 m4/glibc21.m4 m4/iconv.m4 \
	     m4/intdiv0.m4 m4/inttypes_h.m4 m4/inttypes.m4 m4/inttypes-pri.m4 \
	     m4/isc-posix.m4 m4/lcmessage.m4 m4/lib-ld.m4 m4/lib-link.m4 \
	     m4/lib-prefix.m4 m4/progtest.m4 m4/stdint_h.m4 m4/uintmax_t.m4 \
	     m4/ulonglong.m4

MAINTAINERCLEANFILES =	mkinstalldirs install-sh missing *.tar.gz *.spec \
			config.h.in configure Makefile.in config.h \
			config.sub config.guess config.status config.log aclocal.m4 \
			libtool ltconfig ltmain.sh stamp-h* depcomp *.1 *.html \
			ABOUT-NLS po/*~ po/*.pot conf/*~ m4/*~
# NEWS archived as doc/NEWS.old
#NEWS:
#	$(MAKE) -C doc NEWS
#	cp doc/NEWS .

conf_sections.c: $(top_srcdir)/doc/poldek.conf.xml $(top_srcdir)/doc/*.xsl
	         	 doc/conf-xml2.sh c doc/poldek.conf.xml > $@

# the tests of trurlib and tndb are run by check-all only
check-recursive: private SUBDIRS := $(filter-out $(TRURL_DIR) $(TNDB_DIR),$(SUBDIRS))
check-recursive: all-recursive

.PHONY: check-all
check-all: check
	for d in $(TRURL_DIR) $(TNDB_DIR); do $(MAKE) -C $$d check || exit 1; done

.PHONY: check-sh
check-sh:
	$(MAKE) -C tests check-sh

.PHONY: lint lint-full
lint:
	$(MAKE) -C tests lint
lint-full:
	$(MAKE) -C tests lint-full

# a snapshot of HEAD, published as a GitHub prerelease
SNAPSHOT_REPO = poldek-pm/poldek
SNAPSHOT_REMOTE = origin
snapshot_id = `TZ=UTC git log -1 --date=format-local:%Y%m%d%H%M --format=%cd`
# release notes run from the last full release
snapshot_base = `git describe --tags --abbrev=0 --match 'v[0-9]*'`

.PHONY: snapshot snapshot-tarball
snapshot-tarball:
	@if test -n "`git status --porcelain --untracked-files=no`"; then \
		echo "snapshot: commit or stash the changes first" >&2; exit 1; \
	fi
	rm -rf $(distdir)
	$(MAKE) distdir
	id=snap$(snapshot_id); name=$(PACKAGE)-$(VERSION)-$$id; \
	for f in configure.ac configure; do \
		sed -i -E "s/^#?VERSION_STATUS=.*/VERSION_STATUS=\"$$id\"/" $(distdir)/$$f && \
		touch -r $(srcdir)/$$f $(distdir)/$$f || exit 1; \
	done; \
	rm -rf $$name && mv $(distdir) $$name && \
	tar -cf - $$name | xz -c > $$name.tar.xz && rm -rf $$name && \
	echo "$$name.tar.xz"

# the tag must not start with "v", it would trigger release.yml
snapshot:
	@sha=`git rev-parse HEAD`; \
	if ! git branch -r --contains $$sha | grep -q " $(SNAPSHOT_REMOTE)/"; then \
		echo "snapshot: push $$sha to $(SNAPSHOT_REMOTE) first" >&2; exit 1; \
	fi
	$(MAKE) snapshot-tarball
	@id=$(snapshot_id); name=$(PACKAGE)-$(VERSION)-snap$$id; sha=`git rev-parse HEAD`; \
	gh release create --repo $(SNAPSHOT_REPO) --prerelease --target $$sha \
		--title "$(PACKAGE) $(VERSION) snapshot $$id" \
		--generate-notes --notes-start-tag $(snapshot_base) \
		snapshot-$(VERSION)-$$id $$name.tar.xz

dist-hook:
	@if test -d "$(srcdir)/.git"; then \
		echo "Creating ChangeLog" && \
		( cd "$(top_srcdir)" && \
		  echo "# Generated by Makefile. Do not edit."; echo; \
		  $(top_srcdir)/missing --run git log --stat ) > ChangeLog.tmp \
		&& mv -f ChangeLog.tmp $(top_distdir)/ChangeLog \
		|| ( rm -f ChangeLog.tmp ; \
		     echo "Failed to generate ChangeLog" >&2 ); \
	else \
		echo "A git clone is required to generate ChangeLog" >&2; \
	fi

#install-exec-local:
#	$(install_sh) -m 0755 -d $(DESTDIR)$(libexecdir)/$(PACKAGE)
#	$(install_sh) -m 0755 $(vfscripts) $(DESTDIR)$(libexecdir)/$(PACKAGE)

# cleanning up *.la files; who is stupid me or libtool?
install-exec-hook:
	for p in poldek vfile tndb trurl; do                        \
		laf="$(DESTDIR)$(libdir)/lib$$p.la";                    \
		test -f $$laf && perl -pi -e 's|\s\-L[/\w\-\.]+||g;' $$laf; \
	done; \
	$(LN_S) $(PACKAGE) $(DESTDIR)$(bindir)/i$(PACKAGE)

clean-local:
	-rm -f core core.[0-9]* callgrind.out.* tests/core.[0-9]* *.o *.bak *~ *% *\# TAGS gmon.out \#*\# dupa* conf/*~

poldek.pc:
	@ ( echo 'prefix=$(prefix)'; \
		echo 'exec_prefix=$${exec_prefix}'; \
		echo 'libdir=$(libdir)'; \
		echo 'includedir=$${includedir}'; \
		echo ''; \
		echo 'Name: poldek'; \
		echo 'Description: poldek libraries'; \
		echo 'Version: $(VERSION)'; \
		echo 'Requires: '; \
		echo 'Libs: -L$${libdir} -lpoldek -lvfile -ltrurl -ltndb'; \
		echo 'Cflags: -I$${includedir}' ) > poldek.pc


include Makefile.extra
