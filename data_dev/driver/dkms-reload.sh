#!/usr/bin/env bash
#
# Build, install and load the datadev DKMS package from this checkout, in one
# command, after a git pull.
#
#   sudo ./dkms-reload.sh          # GPU nodes  (datadev-gpu-dkms)
#   sudo ./dkms-reload.sh cpu      # CPU nodes  (datadev-dkms)
#
# Everything here can be done by hand, but the sequence is long enough that
# retyping it per driver update invites mistakes -- particularly the version
# string, which changes with every commit and must match the tarball rather than
# whatever `git describe` says in your shell.
#
# Deliberately refuses rather than forces when the module is busy: pulling
# datadev out from under a running DAQ is not a convenience.

set -euo pipefail

VARIANT=${1:-gpu}
case "$VARIANT" in
    gpu) PKG=datadev-gpu-dkms ;;
    cpu) PKG=datadev-dkms     ;;
    *)   echo "usage: $0 [gpu|cpu]" >&2; exit 2 ;;
esac

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: run this with sudo." >&2
    exit 1
fi

cd "$(dirname "$(realpath "$0")")"

# Build the tarball as the invoking user.  Running make as root leaves the
# checkout full of root-owned objects that the owner then cannot clean.
BUILDER=${SUDO_USER:-root}
echo "==> make dkms (as $BUILDER)"
if [ "$BUILDER" != root ]; then
    sudo -u "$BUILDER" make dkms
else
    make dkms
fi

TARBALL=$(ls -t "$PKG"-*.tar.gz 2>/dev/null | head -1) || true
if [ -z "$TARBALL" ]; then
    echo "ERROR: make dkms produced no $PKG-*.tar.gz" >&2
    exit 1
fi
# From the tarball, not from git describe: the Makefile builds the version with
# the user's git config neutralised, so the two can disagree on abbreviation
# length.  This is the same expression the CI packaging scripts use.
DVER=$(tar xzOf "$TARBALL" dkms_source_tree/dkms.conf | sed -n 's/^PACKAGE_VERSION=//p')
if [ -z "$DVER" ]; then
    echo "ERROR: no PACKAGE_VERSION in $TARBALL" >&2
    exit 1
fi
echo "==> $TARBALL -> $PKG/$DVER"

INUSE=$(lsmod | awk '$1 == "datadev" { print $3 }')
if [ -n "${INUSE:-}" ] && [ "$INUSE" != 0 ]; then
    echo "ERROR: datadev is in use by $INUSE; stop the DAQ first." >&2
    exit 1
fi

echo "==> dkms ldtarball / build / install"
# ldtarball refuses when the version is already registered, which is the normal
# case when re-running after a failure, so skip it then rather than abort.  Same
# version means the same commit and therefore the same source -- unless the tree
# is dirty, where the version cannot distinguish two different working states.
if [ -n "$(dkms status -m "$PKG" -v "$DVER" 2>/dev/null)" ]; then
    echo "    $PKG/$DVER is already registered; re-using its source tree"
    case "$DVER" in
        *-dirty) echo "    WARNING: version is -dirty, so the registered source may"
                 echo "             differ from this tree.  Commit, or dkms remove -m"
                 echo "             $PKG -v $DVER --all first." ;;
    esac
else
    dkms ldtarball --archive="$TARBALL"
fi
dkms build   -m "$PKG" -v "$DVER"
dkms install -m "$PKG" -v "$DVER" --force

# Retire every other datadev package and version.  They all install the same
# datadev.ko to the same place, so leaving one behind means modprobe can pick up
# a stale module -- including one of the other variant.
# ':' is a separator as well as '/' and ',': an added-but-not-built entry prints
# as "datadev-dkms/7.5.0: added", and without it the version becomes "7.5.0: added",
# whose removal fails and is swallowed by the || true below.
dkms status | awk -F'[/,:]' '/^datadev(-gpu)?-dkms\//{ print $1"/"$2 }' | sort -u |
while IFS=/ read -r name version; do
    if [ "$name/$version" != "$PKG/$DVER" ]; then
        echo "==> retiring $name/$version"
        dkms remove -m "$name" -v "$version" --all || true
    fi
done

echo "==> reloading the module"
if grep -q '^datadev ' /proc/modules; then
    modprobe -r datadev            # not unconditional: fails if not loaded
    # Confirm rather than assume.  Something that reloads datadev on its own --
    # a datadev.service, an rc.local, a udev rule -- can put it straight back,
    # and then the modprobe below is a no-op and the old module stays resident.
    if grep -q '^datadev ' /proc/modules; then
        echo "ERROR: datadev is loaded again immediately after modprobe -r." >&2
        echo "       Something else is loading it; find and stop that first:"  >&2
        echo "         systemctl list-units '*datadev*'"                       >&2
        echo "         grep -rl datadev /etc/rc.d/rc.local /etc/rc.local \\"   >&2
        echo "              /etc/systemd/system /etc/modules-load.d 2>/dev/null" >&2
        exit 1
    fi
fi
modprobe datadev

echo "==> verifying"
# The resident module's version, not the package's and not the source hash.  srcversion
# is a hash of the .c/.h files, so any change confined to the Makefile or the build
# scripts leaves it identical between two builds -- and then comparing it proves nothing
# about which module is loaded.  That is not hypothetical: it let a run on
# drp-srcf-gpu001 report success while the module from four days earlier was still
# resident, with the new one sitting unused on disk.  GITV is compiled in per build
# (dma_common.c, "DMA Driver's Git Version"), so it is the field that discriminates.
if compgen -G "/proc/datadev_*" >/dev/null; then
    # The `|| true` keeps the -z guard below reachable: under `set -euo pipefail` a grep
    # that matches nothing exits 1, pipefail propagates that through the rest of the
    # pipeline, and -e then exits the script before the message can print.
    LOADED=$(grep -h "DMA Driver's Git Version" /proc/datadev_* |
             head -1 | sed 's/.*: *//' | tr -d '[:space:]' || true)
    if [ -z "$LOADED" ]; then
        echo "ERROR: cannot read the loaded driver's version from /proc/datadev_*." >&2
        exit 1
    fi
    if [ "$LOADED" != "$DVER" ]; then
        echo "ERROR: the loaded module is $LOADED, but $DVER was just installed."   >&2
        echo "       The install succeeded and the reload did not, so the new"      >&2
        echo "       module is on disk and unused.  A reboot or any later modprobe" >&2
        echo "       would switch versions without warning.  Try:"                  >&2
        echo "         sudo modprobe -r datadev && sudo modprobe datadev"           >&2
        echo "       and if that refuses, find what holds it:"                      >&2
        echo "         cat /sys/module/datadev/refcnt"                              >&2
        echo "         ls /sys/module/datadev/holders/"                             >&2
        echo "         sudo fuser -v /dev/datadev_*"                                >&2
        exit 1
    fi
    echo "    loaded module is $LOADED"
else
    echo "    NOTE: no /proc/datadev_*, so the loaded version cannot be confirmed"
fi

RUNNING=$(cat /sys/module/datadev/srcversion)
ONDISK=$(modinfo -F srcversion datadev)
if [ "$RUNNING" != "$ONDISK" ]; then
    echo "ERROR: running module ($RUNNING) is not the one modprobe finds ($ONDISK)." >&2
    echo "       modprobe would load: $(modinfo -n datadev)"                         >&2
    echo "       Modules on this kernel:"                                            >&2
    find "/lib/modules/$(uname -r)" -name 'datadev.ko*' 2>/dev/null | sed 's/^/         /' >&2
    echo "       The running one was loaded from somewhere else, or by something"    >&2
    echo "       that reloaded it.  Candidates:"                                     >&2
    echo "         systemctl list-units '*datadev*'"                                 >&2
    echo "         grep -rl datadev /etc/rc.d/rc.local /etc/rc.local \\"             >&2
    echo "              /etc/systemd/system /etc/modules-load.d 2>/dev/null"         >&2
    exit 1
fi
echo "    module matches what the next boot will load"

if [ "$VARIANT" = gpu ]; then
    # Check the cards exist first.  With none, the glob does not expand, grep fails,
    # and an unguarded test would report success for zero cards.
    if ! compgen -G "/proc/datadev_*" >/dev/null; then
        echo "ERROR: no /proc/datadev_* after loading the module; no cards visible." >&2
        exit 1
    fi
    if grep -h "GPUAsync Support" /proc/datadev_* | grep -qv Enabled; then
        echo "ERROR: a card reports 'GPUAsync Support : Disabled'; this is not a" >&2
        echo "       GPU-enabled driver." >&2
        exit 1
    fi
    echo "    GPUAsync support enabled on all cards"
    grep -h "GPU Async En" /proc/datadev_* | grep -q ": 1" ||
        echo "    NOTE: no card reports 'GPU Async En : 1'; check the card firmware"
fi

echo "==> devices: $(echo /dev/datadev_*)"
echo "==> done: $PKG/$DVER"
