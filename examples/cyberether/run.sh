#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# run.sh wifi|elrs [CyberEther's options]: a demo in CyberEther. Receive only. README.md says what each needs.
# CYBERETHER: the program (default: CyberEther on the PATH); WSDR_MOD: our module's folder (default: build-soapy at the top of the repo)
here=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
case $1 in
wifi) graph=wifi-two-channels.yml; export WSDR_USB3=1 ;; # (an 8812BU at USB 2 is switched to USB 3)
elrs) graph=elrs-80ms.yml ;;
*) echo "usage: run.sh wifi|elrs [CyberEther's options]" >&2; exit 2 ;;
esac
shift
mod=${WSDR_MOD:-$here/../../build-soapy}
app=${CYBERETHER:-CyberEther}
[ -e "$mod/libwsdrSupport.so" ] || { echo "no libwsdrSupport.so in $mod: build it first (README.md)" >&2; exit 1; }
command -v "$app" >/dev/null || { echo "CyberEther not found: set CYBERETHER to its AppImage" >&2; exit 1; }
mod=$(cd "$mod" && pwd) app=$(readlink -f "$(command -v "$app")") # (whole paths: the folder changes below)
if [ $graph = elrs-80ms.yml ]; then
	export ELRS_VIEW_LIB="${ELRS_VIEW_LIB:-$mod/libelrs_view.so}"
	[ -e "$ELRS_VIEW_LIB" ] || { echo "no $ELRS_VIEW_LIB: install libfftw3-dev and build again (README.md)" >&2; exit 1; }
	ELRS_VIEW_LIB=$(readlink -f "$ELRS_VIEW_LIB")
	# A card on vfio-pci (no kernel module) needs more locked memory than a user has, and real-time rights help it: for this process only
	if [ ! -e /dev/mt7921_sdr ] && [ "$(ulimit -l)" != unlimited ]; then
		sudo prlimit --pid $$ --memlock=unlimited --rtprio=50 || echo "without more locked memory the card may not open" >&2
	fi
fi
export SOAPY_SDR_PLUGIN_PATH="$mod"
# One thread for NumPy: with one per core the Wi-Fi decoder starves the display, and samples are lost
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 MKL_NUM_THREADS=1
cd "$here" || exit 1 # (the flowgraphs name their Python files without a folder)
exec "$app" "$@" "$graph"
