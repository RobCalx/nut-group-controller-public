#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Destructive, ngc-test-vm-only snapshot fixture. NEVER run on an actual UPS server.
set -euo pipefail
export LC_ALL=C

die() { echo "STOP: $*" >&2; exit 1; }
[[ $# == 4 && ${1:-} == --snapshot-confirmed ]] ||
    die "Usage: test_release_lifecycle.sh --snapshot-confirmed OLD_DEB FINAL_DEB FINAL_SHA256"
[[ $(id -u) == 0 && $(hostname -s) == ngc-test-vm ]] ||
    die "Root on the authorised snapshot-protected ngc-test-vm only"

pkg=nut-group-controller
monitor=nut-group-monitor
base=/var/lib/$pkg
conf=/etc/nut/$pkg.conf
bin=/usr/sbin/$pkg
unit=/usr/lib/systemd/system/$pkg.service
old=$2
final=$3
final_sha=$4
old_sha=af4b4fff4bb77bd26b3df1b4c44fd9a53be2eaf9b9b7c5063f7509be012a27b2

# Require canonical root-controlled inputs with no writable parent.
trusted() {
    local path=$1 mode=$2 parent perms
    [[ $path = /* && $(realpath -e -- "$path") = "$path" &&
        -f $path && $(stat -c '%u:%g:%a:%h' "$path") = "0:0:$mode:1" ]] ||
        die "Untrusted file: $path"
    parent=$(dirname "$path")
    while :; do
        [[ -d $parent && $(stat -c '%u' "$parent") = 0 ]] ||
            die "Untrusted parent: $parent"
        perms=$(stat -c '%a' "$parent")
        (( (8#$perms & 022) == 0 )) || die "Writable parent: $parent"
        [[ $parent == / ]] && break
        parent=$(dirname "$parent")
    done
}
trusted "$0" 644
verify_archive() {
    local path=$1 version=$2 sha=$3
    trusted "$path" 640
    [[ $(sha256sum "$path" | cut -d' ' -f1) = "$sha" &&
        $(dpkg-deb -f "$path" Package) = "$pkg" &&
        $(dpkg-deb -f "$path" Version) = "$version" &&
        $(dpkg-deb -f "$path" Architecture) = "$(dpkg --print-architecture)" ]] ||
        die "Archive identity mismatch: $path"
}
verify_archive "$old" 1.0.1 "$old_sha"
verify_archive "$final" 1.1 "$final_sha"

status() { dpkg-query -W -f='${db:Status-Status} ${Version}' "$1"; }
inactive_disabled() {
    [[ $(systemctl is-active "$1" || true) = inactive &&
        $(systemctl is-enabled "$1" || true) = disabled &&
        $(systemctl show "$1" -p MainPID --value) = 0 ]] ||
        die "Service not inactive and disabled: $1"
}
no_nut() {
    local running
    running=$(systemctl list-units --type=service --state=running --no-legend 'nut*')
    [[ -z $running ]] || die "Running NUT units: $running"
}
installed() {
    [[ $(status "$pkg") = "installed $1" ]] || die "Unexpected installed version"
    inactive_disabled "$pkg"
    [[ -z $(systemctl show "$pkg" -p DropInPaths --value) ]] || die "Controller drop-in present"
}
monitor_ok() {
    [[ $(status "$monitor") = "installed 1.1.1" ]] || die "Monitor version changed"
    inactive_disabled "$monitor"
    no_nut
}
installed 1.1
monitor_ok

ngc_uid=$(id -u ngc)
ngc_gid=$(id -g ngc)
nut_gid=$(id -g nut)
[[ $ngc_uid != 0 && $ngc_gid != 0 && $nut_gid != 0 &&
    $ngc_gid != "$nut_gid" && $(id -G ngc) = "$ngc_gid" ]] ||
    die "Unexpected service identity"
dir_check() {
    local d=$1 mode=$2 uid=$3 gid=$4
    [[ -d $d && ! -L $d && $(stat -c '%u:%g:%a' "$d") = "$uid:$gid:$mode" ]] ||
        die "Unsafe directory: $d"
}
dir_check "$base" 755 0 0
for mode in test live; do
    dir_check "$base/$mode" 755 0 0
    dir_check "$base/$mode/state" 700 "$ngc_uid" "$ngc_gid"
    dir_check "$base/$mode/publish" 2750 "$ngc_uid" "$nut_gid"
    for leaf in state publish; do
        [[ -z $(ls -A "$base/$mode/$leaf") ]] || die "Durable domain is not empty"
    done
done
[[ -f $conf && ! -L $conf && $(stat -c '%u:%g:%a:%h' "$conf") = "0:$ngc_gid:640:1" ]] ||
    die "Unexpected conffile"
grep -qx 'MODE=TEST' "$conf" || die "Expected TEST configuration"

backup=$(mktemp -d /root/ngc-v11-final-lifecycle.XXXXXX)
echo "Snapshot fixture inventory: $backup"
trap 'echo "STOP: inspect $backup; do not start NUT or controller; restore VM snapshot." >&2' ERR
dpkg-deb -x "$final" "$backup/extracted"
cmp "$bin" "$backup/extracted/$bin"
cmp "$unit" "$backup/extracted/$unit"

fingerprint() {
    find "$base" -printf '%p|%y|%U|%G|%m|%i|%T@\n' | sort
    find "$base" -type f -exec sha256sum {} + | sort
}
identity() { id ngc; getent passwd ngc; getent group ngc; }
fingerprint > "$backup/state.before"
identity > "$backup/identity.before"
cp -a "$conf" "$backup/config.original"
printf '\n# Synthetic lifecycle configuration marker\n' >> "$conf"
cp -a "$conf" "$backup/config.expected"

verify() {
    fingerprint > "$backup/state.after"
    cmp "$backup/state.before" "$backup/state.after"
    identity > "$backup/identity.after"
    cmp "$backup/identity.before" "$backup/identity.after"
    monitor_ok
}
verify_config() { cmp "$conf" "$backup/config.expected"; }
verify_installed() { installed 1.1; verify; }

# Downgrade the accepted final archive to 1.0.1 without starting any unit.
dpkg --no-act --force-confold --install "$old"
dpkg --force-confold --install "$old"
installed 1.0.1
verify
verify_config
echo "Downgrade preserves configuration and empty domains: PASS"

# Opaque, deliberately invalid synthetic data: never run the controller on it.
for mode in test live; do
    file="$base/$mode/state/controller.state"
    install -o ngc -g ngc -m 0600 /dev/null "$file"
    printf 'SYNTHETIC LIFECYCLE TEST: %s\n' "$mode" > "$file"
    if [[ $mode == test ]]; then device=control.test.dev; else device=control.dev; fi
    file="$base/$mode/publish/$device"
    install -o ngc -g nut -m 0640 /dev/null "$file"
    printf 'SYNTHETIC PUBLICATION TEST: %s\n' "$mode" > "$file"
done
fingerprint > "$backup/state.before"

dpkg --force-confold --install "$final"
verify_installed
verify_config
echo "Upgrade preserves configuration and state: PASS"

dpkg --remove "$pkg"
verify
[[ ! -e $bin && ! -L $bin && ! -e $unit && ! -L $unit ]]
verify_config
echo "Removal preserves configuration and state: PASS"

dpkg --force-confold --install "$final"
verify_installed
verify_config
echo "Reinstallation preserves configuration and state: PASS"

dpkg --purge "$pkg"
verify
[[ ! -e $conf && ! -L $conf && ! -e $bin && ! -L $bin && ! -e $unit && ! -L $unit ]]
echo "Purge removes configuration but preserves durable state: PASS"

dpkg --install "$final"
verify_installed
cmp "$conf" "$backup/extracted/$conf"
echo "Fresh installation restores default configuration: PASS"

echo "Final lifecycle summary: 6 passed, 0 failed"
echo "Synthetic state retained; do not start any NUT unit. Restore VM snapshot."
