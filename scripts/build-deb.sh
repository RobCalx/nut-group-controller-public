#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
umask 022
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
binary=$root/build/nut-group-controller
version=${1:-1.1}
case "$version" in *:*) echo "Epoch versions are not supported." >&2; exit 1;; esac
case "$version" in
    1.1) expected_program="nut-group-controller 1.1" ;;
    *) echo "Refusing unapproved package version from 1.1 release tree." >&2; exit 1 ;;
esac
arch=$(dpkg --print-architecture)
dpkg --validate-version "$version"
test -x "$binary"
test "$("$binary" --version)" = "$expected_program"
readelf -h "$binary" >/dev/null
if ! readelf -d "$binary" | grep -Eq 'NEEDED.*libupsclient\.so'; then
    echo "Refusing binary without native libupsclient linkage." >&2
    exit 1
fi

work=$(mktemp -d "$root/build/ngc-deb.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
stage=$work/debian/nut-group-controller
mkdir -p "$stage/DEBIAN"
cat > "$work/debian/control" <<CONTROL
Source: nut-group-controller
Section: admin
Priority: optional
Maintainer: CALX

Package: nut-group-controller
Architecture: any
Description: NUT Shutdown Group Controller
CONTROL
# Analyse the executable from its final path in the package staging tree.
install -D -m 0755 "$binary" "$stage/usr/sbin/nut-group-controller"
deps=$(cd "$work" && dpkg-shlibdeps -O -edebian/nut-group-controller/usr/sbin/nut-group-controller)
shlibs=$(printf '%s\n' "$deps" | sed -n 's/^shlibs:Depends=//p')
test -n "$shlibs"

sed -e "s/@VERSION@/$version/" -e "s/@ARCH@/$arch/" \
    -e "s/@SHLIBS@/$shlibs/" "$root/packaging/debian/control" > "$stage/DEBIAN/control"
install -m 0644 "$root/packaging/debian/conffiles" "$stage/DEBIAN/conffiles"
for script in preinst postinst prerm postrm; do
    sh -n "$root/packaging/debian/$script"
    install -m 0755 "$root/packaging/debian/$script" "$stage/DEBIAN/$script"
done
install -D -m 0644 "$root/packaging/systemd/nut-group-controller.service" \
    "$stage/usr/lib/systemd/system/nut-group-controller.service"
install -D -m 0640 "$root/conf/nut-group-controller.conf.example" \
    "$stage/etc/nut/nut-group-controller.conf"
doc="$stage/usr/share/doc/nut-group-controller"
install -d -m 0755 "$doc/examples"
for file in PACKAGING.md CONFIGURATION.md SYSTEMD.md LIVE.md STATE_FORMAT.md RELEASE_NOTES.md TLS.md RELEASE_CHECKLIST.md; do
    install -m 0644 "$root/docs/$file" "$doc/$file"
done
install -m 0644 "$root/LICENSE" "$doc/LICENSE"
install -m 0644 "$root/docs/COPYRIGHT" "$doc/copyright"
install -m 0644 "$root/conf/control.test.dev.example" "$doc/examples/control.test.dev"
install -m 0644 "$root/packaging/systemd/live.conf.example" "$doc/examples/live.conf.example"
for locale in en de; do
    case "$locale" in
        en) source="$root/docs/man/nut-group-controller.8"; dest="$stage/usr/share/man/man8";;
        de) source="$root/docs/man/de/nut-group-controller.8"; dest="$stage/usr/share/man/de/man8";;
    esac
    install -d -m 0755 "$dest"
    gzip -n -9 -c "$source" > "$dest/nut-group-controller.8.gz"
    chmod 0644 "$dest/nut-group-controller.8.gz"
done
mkdir -p "$root/dist"
package=$root/dist/nut-group-controller_${version}_${arch}.deb
dpkg-deb --root-owner-group --build "$stage" "$work/package.deb"
mv -f -- "$work/package.deb" "$package"
printf 'Package: %s\n' "$package"
