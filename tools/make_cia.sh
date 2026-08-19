#!/usr/bin/env bash
# Packages the already-built APSIS homebrew into apsis.cia.
#
# PLAN.md 11.1: .cia build via bannertool + makerom.
#
# This script does NOT run `make`. It only consumes what `make` already produced
# (apsis.elf and apsis.smdh at the project root) plus the CIA-specific inputs
# this project owns (cia/apsis.rsf, gfx/banner.png, gfx/banner.wav). The Makefile
# `cia` target depends on `all` so this cannot run against a stale .elf; run
# standalone only when you know the build is current.
#
# Two deliberate differences from the sibling script this is adapted from
# (3ds-project-folder/mc/tools/make_cia.sh):
#
#   1. The ICON is the SMDH the normal build already produced, apsis.smdh, not a
#      second one built here with `bannertool makesmdh`. The sibling builds its
#      own because editing its Makefile was out of scope at the time; here the
#      Makefile already bakes apsis.smdh from apsis.png with the same
#      APP_TITLE / APP_DESCRIPTION / APP_AUTHOR strings, so reusing it is the
#      only way to guarantee the .3dsx and the .cia describe the game
#      identically instead of merely similarly. It also means the .cia carries
#      the same 24x24 icon the .3dsx does - the plain 48->24 downscale, which is
#      the open BRANDING.md discrepancy recorded in PLAN.md 10.1.
#   2. The banner audio is REAL. The sibling writes a silent placeholder WAV
#      because bannertool refuses to build a banner without an audio track and
#      that project had no track. APSIS has one: gfx/banner.wav, produced by
#      tools/gen_banner_audio.py in step 10.2.
#
# Usage (from a devkitPro MSYS2 bash prompt):
#   tools/make_cia.sh
#
# Requires bannertool and makerom from the devkitPro toolchain. Neither is on
# PATH in a plain msys2 login shell, so they are located by full path below.

set -u
set -o pipefail

die() {
	echo "make_cia.sh: FAILED - $1" >&2
	exit 1
}

# --- Locate the project root from this script's own path, not the caller's cwd,
# so this works no matter where it is invoked from. ---
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$ROOT" || die "could not cd to project root ($ROOT)"

TARGET=apsis
ELF="$ROOT/$TARGET.elf"
SMDH="$ROOT/$TARGET.smdh"
RSF="$ROOT/cia/$TARGET.rsf"
BANNER_PNG="$ROOT/gfx/banner.png"
BANNER_WAV="$ROOT/gfx/banner.wav"
BUILD="$ROOT/cia/build"
BANNER_BNR="$BUILD/$TARGET.bnr"
OUT_CIA="$ROOT/$TARGET.cia"

# --- 1. Find the tools. ---
find_tool() {
	local name="$1"
	local candidates=()
	if [ -n "${DEVKITPRO:-}" ]; then
		candidates+=("$DEVKITPRO/tools/bin/$name" "$DEVKITPRO/tools/bin/$name.exe")
	fi
	candidates+=("/opt/devkitpro/tools/bin/$name" "/opt/devkitpro/tools/bin/$name.exe")
	candidates+=("/c/devkitPro/tools/bin/$name" "/c/devkitPro/tools/bin/$name.exe")
	for c in "${candidates[@]}"; do
		if [ -x "$c" ]; then
			echo "$c"
			return 0
		fi
	done
	if command -v "$name" >/dev/null 2>&1; then
		command -v "$name"
		return 0
	fi
	return 1
}

MAKEROM="$(find_tool makerom)" || die "makerom not found. Checked \$DEVKITPRO/tools/bin, /opt/devkitpro/tools/bin, /c/devkitPro/tools/bin and \$PATH."
BANNERTOOL="$(find_tool bannertool)" || die "bannertool not found. Checked \$DEVKITPRO/tools/bin, /opt/devkitpro/tools/bin, /c/devkitPro/tools/bin and \$PATH."

# --- 2. Verify the game build already ran. ---
[ -f "$ELF" ]  || die "$ELF is missing. Run the game build first: (from $ROOT) make"
[ -f "$SMDH" ] || die "$SMDH is missing. It is a normal build output - run: (from $ROOT) make"

# --- 3. Verify the CIA's own inputs are present. These are checked-in files and
# generated art, not build outputs; a missing one is a real problem, not
# something to paper over by generating a substitute. ---
[ -f "$RSF" ]        || die "$RSF is missing. This is a checked-in file, not a build output."
[ -f "$BANNER_PNG" ] || die "$BANNER_PNG is missing. Regenerate it: python tools/gen_banner.py"
[ -f "$BANNER_WAV" ] || die "$BANNER_WAV is missing. Regenerate it: python tools/gen_banner_audio.py"

mkdir -p "$BUILD" || die "could not create $BUILD"

# --- 4. Build the banner. bannertool requires the image to be exactly 256x128
# and refuses to run without an audio track; gfx/banner.png and gfx/banner.wav
# are both step 10.2 outputs and satisfy that. ---
echo "make_cia.sh: building banner from $BANNER_PNG + $BANNER_WAV ..."
"$BANNERTOOL" makebanner \
	-i "$BANNER_PNG" \
	-a "$BANNER_WAV" \
	-o "$BANNER_BNR" \
	|| die "bannertool makebanner failed - see its output above."
[ -f "$BANNER_BNR" ] || die "bannertool makebanner reported success but $BANNER_BNR does not exist."

# --- 5. makerom: elf + rsf + icon + banner -> .cia. Same flag set as both
# sibling projects (-exefslogo -target t), because that is the proven-working
# combination rather than a new invention. ---
echo "make_cia.sh: running makerom ..."
"$MAKEROM" -f cia -o "$OUT_CIA" \
	-elf "$ELF" \
	-rsf "$RSF" \
	-icon "$SMDH" \
	-banner "$BANNER_BNR" \
	-exefslogo -target t \
	|| die "makerom failed - see its output above. Any half-built file was NOT treated as a valid .cia; check $OUT_CIA by hand before trusting it."

[ -f "$OUT_CIA" ] || die "makerom reported success but $OUT_CIA does not exist."

SIZE="$(wc -c < "$OUT_CIA" | tr -d ' ')"
echo "make_cia.sh: built $OUT_CIA ($SIZE bytes)"
