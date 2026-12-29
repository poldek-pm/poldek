#!/bin/sh
#
# Updates a repository from a transaction of poldek --destination (--dn);
# poldek runs it as "pset-pm.sh TSDIR" when given --pmcmd.
#
# Macros of the destination's [source] section say where its directory is:
#   _remote_host   the host to reach with ssh/scp; by default the host of
#                  the destination's URL (none for a path, test:// and file://)
#   _local_path    the directory there (or here, without a host); by default
#                  the destination's path, so needed for a URL
# e.g.
#   [source]
#   name = nscore
#   path = https://example.com/rpms/x86_64/
#   _local_path = /srv/rpms/x86_64
# Each directory gets one ssh to check its files to remove, one for its
# removals, one scp for its additions and one ssh for "poldek --mkidx" there. A removed package file is moved to the
# directory's .archive/, which the index leaves out. A reference: copy it and
# adapt.
#
# TSDIR/manifest, one entry a line:
#   dest TYPE PATH   a directory of the destination the transaction changes,
#                    as poldek knows it (path or URL), and its index type
#                    ("dir": no index); one line for each such directory
#   macro NAME VALUE a _macro of the [source] section of the directory
#                    above, expanded
#   op OPTION        an option of the transaction: "justdb" (--justdb), only
#                    the indexes are to be updated, no package file; "test"
#                    (-tt, rpm's --test), nothing is to be changed
#   rm NAME PATH     package file NAME is to be removed from directory PATH
#   add NAME PATH    TSDIR/NAME (perhaps a symlink) is to be added to PATH
# The rm entries come before the add ones. An exit code other than 0 fails
# the transaction and poldek leaves TSDIR in place.
#
# It says what it does to each directory, a line for each package file
# moved to .archive/ or added and for the index made. A package file to
# remove that is not there (a stale index) fails it before anything is
# changed. With "op test" it says what it would do and checks
# that each directory is there and writable and the files to remove are
# there, changing nothing.
#
# The manifest is read on descriptor 3: ssh and the like read stdin. Its
# fields are separated by white space, unquoted: names and paths with white
# space are not supported.
#
# POLDEK: the poldek to run here (default: poldek)
# POLDEK_REMOTE: the poldek to run on a remote host (default: poldek)

set -eu

if [ $# -ne 1 ] || [ ! -f "$1/manifest" ]; then
    echo "usage: ${0##*/} TSDIR" >&2
    exit 2
fi

tsdir=$(cd "$1" && pwd)
manifest=$tsdir/manifest
poldek=${POLDEK:-poldek}
poldek_remote=${POLDEK_REMOTE:-poldek}

# the value of macro NAME of destination directory DIR, empty if none
macro() (
    dir=$1 name=$2 curr=
    while read -r op arg val <&3; do
        case $op in
            dest)  curr=$val ;;
            macro) if [ "$curr" = "$dir" ] && [ "$arg" = "$name" ]; then
                       printf '%s\n' "$val"
                       return 0
                   fi ;;
        esac
    done 3< "$manifest"
)

# the host of destination DIR, empty for this machine
remote_host() (
    host=$(macro "$1" _remote_host)
    if [ -z "$host" ]; then
        case $1 in
            test://*|file://*|/*) ;;
            *://*) host=${1#*://}
                   host=${host%%/*}
                   host=${host##*@}
                   host=${host%%:*} ;;
        esac
    fi
    printf '%s\n' "$host"
)

# the directory of destination DIR on its host
localdir() (
    path=$(macro "$1" _local_path)
    printf '%s\n' "${path:-$1}"
)

# the names of the OP (rm or add) entries of directory DIR, one a line
names() (
    while read -r op name dir <&3; do
        if [ "$op" = "$1" ] && [ "$dir" = "$2" ]; then
            printf '%s\n' "$name"
        fi
    done 3< "$manifest"
)

# S quoted for a remote shell
quote() {
    printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"
}

# moves its file arguments to .archive/
archive='mkdir -p .archive && mv -f -- "$@" .archive/'

# fails if a file argument is missing, naming it
present='m=; for f; do [ -e "$f" ] || { echo "$f: no such file" >&2; m=1; }; done; [ -z "$m" ]'

# the package files to remove from directory DIR on HOST in LDIR are there:
# one missing means a stale index of the destination
check_rms() (
    dir=$1 host=$2 ldir=$3
    rms=$(names rm "$dir")
    [ -n "$rms" ] || exit 0

    if [ -n "$host" ]; then
        printf '%s\n' "$rms" |
            ssh "$host" "cd $(quote "$ldir") && xargs sh -c $(quote "$present") sh"
    else
        cd "$ldir" && printf '%s\n' "$rms" | xargs sh -c "$present" sh
    fi || {
        echo "${0##*/}: ${host:+$host:}$ldir: package files missing, stale index" >&2
        exit 1
    }
)

# tells what is done (or with -tt would be) to directory DIR, at WHERE
say() {
    names rm "$1" | sed "s|.*|$2: mv & .archive/|"
    names add "$1" | sed "s|^|$2: add |"
}

# rm (archive) and add the packages of directory DIR on HOST (empty: here)
# in LDIR
apply() (
    dir=$1 host=$2 ldir=$3
    rms=$(names rm "$dir")
    adds=$(names add "$dir")

    say "$dir" "${host:+$host:}$ldir"
    if [ -n "$rms" ]; then
        if [ -n "$host" ]; then
            printf '%s\n' "$rms" |
                ssh "$host" "cd $(quote "$ldir") && xargs sh -c $(quote "$archive") sh"
        else
            cd "$ldir" && printf '%s\n' "$rms" | xargs sh -c "$archive" sh
        fi
    fi

    if [ -n "$adds" ]; then
        set -f
        set -- $adds
        set +f
        cd "$tsdir"
        if [ -n "$host" ]; then
            scp -q -- "$@" "$host:$ldir/"
        else
            cp -L -- "$@" "$ldir/"
        fi
    fi
)

# -tt: what would be done in directory DIR on HOST in LDIR, if it is writable
check() (
    dir=$1 host=$2 ldir=$3 type=$4
    where=${host:+$host:}$ldir

    if [ -n "$host" ]; then
        ssh -n "$host" "test -d $(quote "$ldir") && test -w $(quote "$ldir")"
    else
        test -d "$ldir" && test -w "$ldir"
    fi || { echo "${0##*/}: $where: not a writable directory" >&2; exit 1; }

    if [ -z "$justdb" ]; then
        check_rms "$dir" "$host" "$ldir"
        say "$dir" "$where"
    fi
    [ "$type" = dir ] || echo "$where: mkidx --mt $type"
)

mkidx() (
    host=$1 ldir=$2 type=$3
    echo "${host:+$host:}$ldir: mkidx --mt $type"
    if [ -n "$host" ]; then
        ssh "$host" "$poldek_remote --noconf -s $(quote "$ldir") --mkidx --mt $type" < /dev/null
    else
        $poldek --noconf -s "$ldir" --mkidx --mt "$type" < /dev/null
    fi
)

justdb= test=
while read -r op arg path <&3; do
    case $op in
        dest)
            case $(localdir "$path") in
                /*) ;;
                *)  echo "${0##*/}: $path: not a directory, no _local_path macro" >&2
                    exit 1 ;;
            esac
            ;;
        op)
            case $arg in
                justdb) justdb=1 ;;
                test)   test=1 ;;
            esac
            ;;
    esac
done 3< "$manifest"

# nothing is changed before all the files to remove are found
if [ -z "$test$justdb" ]; then
    while read -r op type dir <&3; do
        [ "$op" = dest ] || continue
        check_rms "$dir" "$(remote_host "$dir")" "$(localdir "$dir")"
    done 3< "$manifest"
fi

while read -r op type dir <&3; do
    [ "$op" = dest ] || continue
    host=$(remote_host "$dir")
    ldir=$(localdir "$dir")

    if [ -n "$test" ]; then
        check "$dir" "$host" "$ldir" "$type"
        continue
    fi

    [ -n "$justdb" ] || apply "$dir" "$host" "$ldir"
    [ "$type" = dir ] || mkidx "$host" "$ldir" "$type"
done 3< "$manifest"
