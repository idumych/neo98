#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# build-deb.sh — neo98_<version>-<revision>_<amd64|arm64>.deb for VitruvianOS
# (V\OS), a BeOS-like OS based on Linux.
#
#   . .vos-sdk/sdk/env.sh             # tools/vos-sdk/make-sdk.sh: V\OS's headers, libraries, rc/xres/resattr
#   sh packaging/vos/build-deb.sh     # builds build/vos/neo98-host, then packages it
#
# Its own script rather than the beos-app-platforms template, as for Renku: Neo98
# builds with tools/vos_app.py, not a Makefile, and ships its DOS machine and
# setup scripts beside the app. Release packages come from .github/workflows/deb.yml
# (Debian trixie, V\OS 0.7's userland). What is in it:
#   /system/apps/Neo98                      neo98-host, with its resources
#   /usr/lib/neo98/libdosbox-pure.so        the DOS machine (found as ../lib/neo98 from
#                                           /system/apps, /system/lib being /lib)
#   /usr/lib/neo98/libunicorn.so.2          arm64 only: Unicorn, for 16-bit code (the
#                                           host's run path is /usr/lib/neo98)
#   /system/data/neo98/setup/tools          the setup scripts, as in the Linux package
#   /system/data/deskbar/menu/Applications/Neo98, /usr/bin/neo98   links to the app
#   /usr/share/neo98/apps_attrs.tar         its BeOS attributes, which dpkg drops:
#                                           postinst puts them on the app
#   /usr/share/doc/neo98                    copyright (COPYING), THIRD_PARTY.md, LICENSES
# On amd64 the direct engine runs the programs' x86 code on the processor; on arm64
# FEXCore translates it (tools/vos_app.py).
set -eu
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
. ./haiku-app.env

ARCH=$(dpkg --print-architecture 2>/dev/null || echo amd64)
case "$ARCH" in amd64|arm64) ;; *) echo "build-deb: no Neo98 engine for $ARCH" >&2; exit 1 ;; esac
# Any V\OS 0.7 build: the release's own version, never the nightly the SDK took.
VOS_DEPENDS="vos (>= 0.7.0), vos (<< 0.8~)"
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(git log -1 --format=%ct 2>/dev/null || date +%s)}"
B="$ROOT/build/vos"
PKG="$B/deb/${APP_CMD}_${VERSION}-${REVISION}_${ARCH}"
OUT="$ROOT/${APP_CMD}_${VERSION}-${REVISION}_${ARCH}.deb"
for tool in rc xres resattr dpkg-deb tar python3 strip; do
	command -v "$tool" >/dev/null 2>&1 || {
		echo "build-deb: '$tool' not found in PATH (source the SDK's env.sh?)" >&2; exit 1; }
done

# 1. The host and its DOS core, with the direct engine (amd64) or FEXCore (arm64)
[ "${NO_BUILD:-}" = 1 ] || NEO98_VERSION="$VERSION" python3 tools/vos_app.py
if [ "$ARCH" = amd64 ]; then
	if grep -q uc_open "$B/neo98-host"; then echo "build-deb: neo98-host links Unicorn" >&2; exit 1; fi
else
	grep -q FEXCore "$B/neo98-host" || { echo "build-deb: neo98-host has no FEXCore" >&2; exit 1; }
fi

# 2. Package tree. Stripped before xres, which appends the resources after the ELF data.
rm -rf "$B/deb"
APP="$PKG/system/apps/$APP_NAME"
TOOLS="$PKG/system/data/neo98/setup/tools"
mkdir -p "$PKG/DEBIAN" "$PKG/system/apps" "$PKG/system/data/deskbar/menu/Applications" "$TOOLS" \
	"$PKG/usr/bin" "$PKG/usr/lib/neo98" "$PKG/usr/share/$APP_CMD" "$PKG/usr/share/doc/$APP_CMD"
strip --strip-unneeded -o "$APP" "$B/neo98-host"
strip --strip-unneeded -o "$PKG/usr/lib/neo98/libdosbox-pure.so" "$B/libdosbox-pure.so"
chmod 0755 "$APP"; chmod 0644 "$PKG/usr/lib/neo98/libdosbox-pure.so"
if [ "$ARCH" = arm64 ]; then
	strip --strip-unneeded -o "$PKG/usr/lib/neo98/libunicorn.so.2" "$B/libunicorn.so.2"
	chmod 0644 "$PKG/usr/lib/neo98/libunicorn.so.2"
fi

# Resources: signature, flags, file types, version and the icon of tools/renku_icon.py.
# rc appends .rsrc to a name without it (vitruvianos.md); xres and resattr want absolute paths.
python3 tools/renku_icon.py "$B/icon.rdef" >/dev/null
cat "$RDEF" "$B/icon.rdef" > "$B/neo98.rdef"
rc -o "$B/neo98.rsrc" "$B/neo98.rdef"
xres -o "$APP" "$B/neo98.rsrc"

ln -s "/system/apps/$APP_NAME" "$PKG/system/data/deskbar/menu/Applications/${DESKBAR_NAME:-$APP_NAME}"
ln -s "/system/apps/$APP_NAME" "$PKG/usr/bin/$APP_CMD"
for name in linux_setup.py setup_win98.py win98_import.py win98_c.py win98_folder.py win98_short_names.py \
		win98_time_zone.py win98_glide_driver.py win98_first_boot.py win98_cabs.py win98_iso.py win98_source.py \
		win98_boot.py import_registry.py provenance.py win98_isos.json; do
	cp "tools/$name" "$TOOLS/"
done
cp -r tools/freedos_boot "$TOOLS/"

# 3. Attributes. dpkg drops xattrs, so they ship on an EMPTY placeholder in a
#    tarball, and postinst copies the attributes (not the file) onto the app.
STAGE="$B/deb/attrs"
mkdir -p "$STAGE/system/apps"
: > "$STAGE/system/apps/$APP_NAME"
resattr -O -o "$STAGE/system/apps/$APP_NAME" "$B/neo98.rsrc"
# BEOS:TYPE as mimeset would set it: 'MIMS' (little-endian) + NUL-terminated value
TYPE_HEX=534d494d$(printf '%s' application/x-vnd.Be-elfexecutable | od -A n -t x1 | tr -d ' \n')00
python3 -c 'import os,sys; os.setxattr(sys.argv[1], "user.beos.BEOS:TYPE", bytes.fromhex(sys.argv[2]))' \
	"$STAGE/system/apps/$APP_NAME" "$TYPE_HEX"
tar --xattrs --xattrs-include='user.*' --owner=0 --group=0 --numeric-owner \
	--mtime="@$SOURCE_DATE_EPOCH" -cf "$PKG/usr/share/$APP_CMD/apps_attrs.tar" \
	-C "$STAGE" "./system/apps/$APP_NAME"

# 4. Docs
D="$PKG/usr/share/doc/$APP_CMD"
cp COPYING "$D/copyright"
cp THIRD_PARTY.md "$D/"
cp -r LICENSES "$D/"
gzip -9n -c packaging/debian/changelog > "$D/changelog.Debian.gz"
gzip -9n -c docs/VOS.md > "$D/VOS.md.gz"

# 5. Control files
sed -e "s|@APP_NAME@|$APP_NAME|g" -e "s|@APP_CMD@|$APP_CMD|g" \
	packaging/vos/postinst.in > "$PKG/DEBIAN/postinst"
chmod 0755 "$PKG/DEBIAN/postinst"
SIZE=$(du -sk --apparent-size --exclude=DEBIAN "$PKG" | cut -f1)
LONGDESC=$(sed -e 's/^$/./' -e 's/^/ /' "$DESCRIPTION_FILE")
cat > "$PKG/DEBIAN/control" <<EOF
Package: $APP_CMD
Version: ${VERSION}-${REVISION}
Architecture: ${ARCH}
Maintainer: ${PACKAGER}
Installed-Size: ${SIZE}
Depends: ${VOS_DEPENDS}, libc6 (>= 2.38), libstdc++6 (>= 13), libgcc-s1 (>= 3.0), attr${DEB_DEPENDS_EXTRA:+, $DEB_DEPENDS_EXTRA}
Recommends: ${DEB_RECOMMENDS}
Suggests: ${DEB_SUGGESTS}
Section: ${DEB_SECTION}
Priority: optional
Homepage: ${HOMEPAGE}
Description: ${SUMMARY}
${LONGDESC}
EOF
( cd "$PKG" && find . -type f ! -path './DEBIAN/*' -printf '%P\0' \
	| sort -z | xargs -0 md5sum ) > "$PKG/DEBIAN/md5sums"
find "$PKG" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
chmod -R u+rwX,go+rX,go-w "$PKG"

dpkg-deb --root-owner-group -Zxz --build "$PKG" "$OUT"
echo "Built $OUT"
