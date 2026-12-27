#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# build-hpkg.sh — neo98-<version>-1-x86_64.hpkg for Renku OS, cross-built on Linux.
#
#   . /path/to/renku/tc/env.sh        # Renku's cross toolchain: gcc, rc, xres, addattr, package
#   sh packaging/renku/build-hpkg.sh  # builds neo98-host with the direct engine, then packages
#
# Its own script rather than the beos-app-platforms template: Neo98 builds with
# tools/renku_app.py, not a Makefile, and ships its DOS machine beside the app.
# What is in it, from /boot/system:
#   apps/Neo98/Neo98                  neo98-host, with resources and Tracker's attributes
#   apps/Neo98/libdosbox-pure.so      the DOS machine (tools/host_dos_renku.h finds it there)
#   bin/neo98, data/deskbar/menu/Applications/Neo98   links to the app
#   data/neo98/setup/tools            the setup scripts, as in the Linux package; they need
#                                     Python 3 (from HaikuPorts on Renku OS)
#   boot/post-install, pre-uninstall  the file types of Windows (setmime)
#   documentation/packages/neo98      COPYING, THIRD_PARTY.md, LICENSES
# No Unicorn: the direct build doesn't link it. It links the Vulkan loader
# (lib:libvulkan); 3D also wants a driver (mesa_lavapipe, RenkuOSPorts' with
# VK_RENKU_surface for the picture) and HaikuPorts' shaderc for shaders.
set -eu
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
. ./haiku-app.env
[ -n "$VERSION" ] || { echo "build-hpkg: no release tag to take the version from" >&2; exit 1; }
for tool in "$CXX" rc xres addattr package; do
	command -v "$tool" >/dev/null 2>&1 || { echo "build-hpkg: '$tool' not found; source the cross toolchain's env.sh" >&2; exit 1; }
done
STRIP=${CXX%g++}strip
OUT="$ROOT/build/${APP_CMD}-${VERSION}-${REVISION}-x86_64.hpkg"
B="$ROOT/build/renku"

# 1. The host and its DOS core, with the direct engine
[ "${NO_BUILD:-}" = 1 ] || NEO98_RENKU_CPU=direct python3 tools/renku_app.py --host
if grep -q uc_open "$B/neo98-host"; then echo "build-hpkg: neo98-host links Unicorn" >&2; exit 1; fi

# 2. Package tree
PKG="$B/hpkg"
rm -rf "$PKG"
APP="$PKG/$APP_PATH"
mkdir -p "$(dirname "$APP")" "$PKG/bin" "$PKG/data/deskbar/menu/Applications" "$PKG/data/neo98/setup/tools" \
	"$PKG/boot/post-install" "$PKG/documentation/packages/$APP_CMD"
"$STRIP" --strip-unneeded -o "$APP" "$B/neo98-host"
"$STRIP" --strip-unneeded -o "$(dirname "$APP")/libdosbox-pure.so" "$B/libdosbox-pure.so"

# Resources: signature, flags, file types, version and icon. Stripped first: xres
# appends them after the ELF data.
python3 tools/renku_icon.py "$B/icon.rdef" >/dev/null
IFS=. read -r MAJOR MIDDLE MINOR <<VER
$VERSION
VER
{
	cat packaging/renku/neo98.rdef
	printf 'resource app_version {\n\tmajor = %s, middle = %s, minor = %s,\n\tvariety = B_APPV_FINAL, internal = %s,\n\tshort_info = "Neo98",\n\tlong_info = "Neo98 %s: %s"\n};\n' \
		"$MAJOR" "$MIDDLE" "${MINOR:-0}" "$REVISION" "$VERSION" "$SUMMARY"
	cat "$B/icon.rdef"
} > "$B/neo98.rdef"
rc -o "$B/neo98.rsrc" "$B/neo98.rdef"
xres -o "$APP" "$B/neo98.rsrc"
# The attributes mimeset would set from them on Renku OS (package create keeps them)
addattr -t mime BEOS:TYPE application/x-vnd.Be-elfexecutable "$APP"
addattr -t mime BEOS:APP_SIG "$APP_SIG" "$APP"
printf '\001\000\000\000' > "$B/appflags"   # B_MULTIPLE_LAUNCH, int32
addattr -f "$B/appflags" -c APPF BEOS:APP_FLAGS "$APP"
python3 - "$B/icon.rdef" "$B/icon.hvif" <<'PY'
import re, sys
text = open(sys.argv[1]).read()
open(sys.argv[2], 'wb').write(bytes.fromhex(''.join(re.findall(r'\$"([0-9A-F]+)"', text))))
PY
addattr -f "$B/icon.hvif" -c VICN BEOS:ICON "$APP"

ln -s "../$APP_PATH" "$PKG/bin/$APP_CMD"
ln -s "../../../../$APP_PATH" "$PKG/data/deskbar/menu/Applications/$DESKBAR_NAME"
for name in linux_setup.py setup_win98.py win98_import.py win98_c.py win98_folder.py win98_short_names.py \
		win98_time_zone.py win98_glide_driver.py win98_first_boot.py win98_cabs.py win98_iso.py win98_source.py \
		win98_boot.py import_registry.py provenance.py win98_isos.json; do
	cp "tools/$name" "$PKG/data/neo98/setup/tools/"
done
cp -r tools/freedos_boot "$PKG/data/neo98/setup/tools/"
cp packaging/renku/neo98-file-types "$PKG/boot/post-install/"
cp packaging/renku/neo98-file-types-remove "$PKG/boot/post-install/"
chmod 755 "$PKG/boot/post-install/"*
D="$PKG/documentation/packages/$APP_CMD"
cp COPYING THIRD_PARTY.md "$D/"
cp -r LICENSES "$D/"

# 3. .PackageInfo
DESC=$(sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e '2,$s/^/\t/' packaging/renku/description.txt)
REQ=""
for r in $HPKG_REQUIRES_EXTRA; do REQ="$REQ
	$r"; done
cat > "$PKG/.PackageInfo" <<INFO
name			$APP_CMD
version			$VERSION-$REVISION
architecture	x86_64
summary			"$SUMMARY"
description		"$DESC"
packager		"$PACKAGER"
vendor			"$APP_NAME"
copyrights		{
	"$COPYRIGHT"
}
licenses		{
	"$LICENSE_NAME"
}
urls			{
	"$HOMEPAGE"
}
provides		{
	$APP_CMD = $VERSION
	app:$APP_NAME = $VERSION
	cmd:$APP_CMD
}
requires		{
	haiku >= r1~beta6$REQ
}
post-install-scripts {
	"boot/post-install/neo98-file-types"
}
pre-uninstall-scripts {
	"boot/post-install/neo98-file-types-remove"
}
INFO

# 4. Package
rm -f "$OUT"
package create -C "$PKG" "$OUT"
package list -i "$OUT" >/dev/null
echo "Built $OUT"
