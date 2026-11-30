/*
  Copyright (C) 2026 PLD Linux Team <feedback@pld-linux.org>

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License version 2 as
  published by the Free Software Foundation (see file COPYING for details).

  You should have received a copy of the GNU General Public License along
  with this program; if not, write to the Free Software Foundation, Inc.,
  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#ifndef POLDEK_PKG_INTERN_H
#define POLDEK_PKG_INTERN_H

#include <stdint.h>

struct pkg;

/* pkg.c: is "name = e:v-r" the package itself? rpm puts it into every
   package's Provides; the loaders skip it, as caps do not hold it and
   pkg_cap_iter yields it */
int pkg__is_selfcap(const struct pkg *pkg, const char *name, int32_t epoch,
                    const char *ver, const char *rel, unsigned relflags);

#endif
