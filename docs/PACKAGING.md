# Debian packaging — released versions

Version 1.0 passed final package and installed acceptance on ngc-test-vm
on 2026-12-28. Preserve the exact accepted archive; a later documentation
update does not require replacing that archive under the same version.
Version 1.0.1 includes the optional OFF-status compatibility correction
and passed final installed acceptance on ngc-test-vm on 2026-12-28. The
shipped template explicitly defaults to NO. The tested amd64 archive
SHA256 and upgrade details are recorded in TESTING.md.
The executable supports explicit foreground TEST and LIVE publication.
The installed service and default configuration remain TEST by default. The
package provisions separate empty LIVE directories, but does not create
a control definition, initialise an event or activate LIVE. The LIVE drop-in is packaged as a documentation example only.

Version 1.1 was technically accepted on a dedicated development VM
and released in the original private repository on 29 December 2026.
The public source snapshot retains the same runtime source, packaging
scripts and service unit, with public-facing documentation and
anonymised test identifiers. The original tested Debian archives are
not distributed by this public source repository. Any rebuilt archive
requires its own acceptance. Historical acceptance of the original 1.1
archive is recorded in [TESTING.md](TESTING.md) and
[RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md): 991 check executions,
including 31 repeated package checks, zero failures.
Site-specific migration and LIVE activation remain separate.

## Build prerequisites

Debian Linux, a C17 compiler and make, pkg-config, libupsclient-dev,
dpkg-dev, binutils, gzip and Python 3 (for tests). Build as an ordinary
user on the development machine:

```sh
make test
make test-package
dpkg-deb --info dist/nut-group-controller_1.1_$(dpkg --print-architecture).deb
```

The package builder selects the actual native executable, rejects binaries
without real libupsclient linkage, and resolves its shared-library
dependencies using dpkg-shlibdeps. No root access, system service or UPS
is required for building. The builder accepts only the exact 1.1
package label for the 1.1 binary; it refuses development, candidate
and other version labels.
The packaged executable reports 1.1. The sequential ordinary-user
`make test-release` target performs a clean build and full native
preflight, building but never installing the package. Preserve the
reported archive digest for subsequent final archive checks. Do not reuse
a final or accepted candidate version for changed package bytes.

## Installed content and prerequisites

The package depends on nut-client, adduser, systemd and the resolved
native libraries. The separate nut-server package (including a suitable
dummy-ups driver) is needed when deploying a compatible local NUT
server, but is not installed merely as a dependency of this package.
A NUT server with the real UPS and a separate TEST logical control
device is required for end-to-end TEST operation, or an isolated mock
NUT server on the development machine. PLAIN is the default transport;
use a trusted, isolated network for it. NUT_TRANSPORT=TLS_REQUIRED enables
verified TLS with an administrator-provisioned read-only NSS SQL client
trust database; see [TLS.md](TLS.md). The runtime uses the resolved
libupsclient and NSS shared libraries. certutil (libnss3-tools) is needed
only by the administrator to provision or renew the trust database, not
as a runtime dependency of this package.

| Path | Purpose |
|---|---|
| /usr/sbin/nut-group-controller | Native executable |
| /etc/nut/nut-group-controller.conf | Registered conffile, TEST, control-test device |
| /usr/lib/systemd/system/nut-group-controller.service | TEST-default unit, not enabled by package |
| /var/lib/nut-group-controller/test/state | Private service state, mode 0700, ngc:ngc |
| /var/lib/nut-group-controller/test/publish | TEST publisher, mode 2750, ngc:nut |
| /var/lib/nut-group-controller/live/state | Separate LIVE state, mode 0700, ngc:ngc |
| /var/lib/nut-group-controller/live/publish | LIVE publisher, mode 2750, ngc:nut |
| /run/nut-group-controller-test | Private volatile status, systemd creates on service start only |
| /run/nut-group-controller-live | Private volatile status, explicit LIVE override only |
| /usr/share/doc/nut-group-controller/ | Documentation, canonical TEST definition and inactive LIVE drop-in example |
| /usr/share/man/man8/nut-group-controller.8.gz | English manual |
| /usr/share/man/de/man8/nut-group-controller.8.gz | German manual |

The maintainer scripts create or verify the non-login ngc:ngc system
identity (distinct from nut:nut, with no supplementary groups), secure
the root-owned conffile (0640 root:ngc), and provision or validate the
private directory layout. Existing directories with unexpected ownership
or mode are refused, not repaired. The scripts do not create or alter
control.test.dev, control.dev, event records, locks or any NUT server configuration. The
shipped example is documentation only, not a live publication target.

No service is started or enabled during install or upgrade. Upgrades
and removal stop only this controller's unit before replacing or
removing its files. Normal removal disables the unit. The package does
not remove the ngc identity or durable state/publication directories,
including on purge; only dpkg-managed conffiles follow the usual purge
semantics. Never remove an active event merely to recover from a
mismatched or missing record.

## First TEST start

Do not start until a separate TEST control device has been provisioned.
Review the configuration and validate it from a root shell with:

```sh
runuser -u ngc -- /usr/sbin/nut-group-controller --check-config
man 8 nut-group-controller
```

The shipped example uses control-test to avoid selecting the existing
production control device. It is not a site policy. Use only a separate
TEST NUT instance or deliberately isolated control device whose driver
reads the TEST publication file. Never connect production LIVE monitors
to this device. The package does not modify ups.conf or start a driver.

Only for a deliberately new TEST fixture, verify that the controller is
stopped, that no record or control definition exists, and that no
previous event must be preserved. Explicitly create the canonical TEST
file using the unprivileged ngc identity:

```sh
test ! -e /var/lib/nut-group-controller/test/state/controller.state
test ! -L /var/lib/nut-group-controller/test/state/controller.state
runuser -u ngc -- sh -c '
    set -euC
    umask 0027
    test ! -e "$1" && test ! -L "$1"
    cat "$2" > "$1"
' sh /var/lib/nut-group-controller/test/publish/control.test.dev \
    /usr/share/doc/nut-group-controller/examples/control.test.dev
```

The setgid publication directory gives the file group nut; verify
ngc:nut 0640. Once the separate TEST NUT device advertises zero and
the real or simulated UPS reports stable mains, the administrator may
explicitly initialise state in a foreground session:

```sh
runuser -u ngc -- /usr/sbin/nut-group-controller --run-test \
    --config /etc/nut/nut-group-controller.conf \
    --state-dir /var/lib/nut-group-controller/test/state \
    --publish-dir /var/lib/nut-group-controller/test/publish --initialise
```

Wait for startup reconciliation, then stop with SIGINT. This step does
not authorise an inferred reset or repair. Normal systemd starts omit
--initialise and require existing durable state.

```sh
systemctl start nut-group-controller.service
nut-group-controller --status
journalctl -u nut-group-controller.service --no-pager
systemctl stop nut-group-controller.service
```

The status directories and files are not included in the archive and
are not created by package installation. systemd owns their lifecycle.

Do not enable boot-time start until the site-specific deployment is accepted. Check
[SYSTEMD.md](SYSTEMD.md) for the isolated systemd acceptance. Production
migration is not part of this package. See [LIVE.md](LIVE.md) for mode
separation and prerequisites for the separately reviewed LIVE activation.

## Package lifecycle acceptance

The historical root-only fixture in [TESTING.md](TESTING.md)
checked upgrade from dev1 to dev2, removal and reinstallation with real synthetic
TEST and LIVE state on ngc-test-vm. The full RC1 lifecycle (downgrade,
upgrade, remove, reinstall, purge, fresh install) also passed in a
maintainer-authorised ZFS snapshot test of ngc-test-vm, with all NUT
services stopped. The exact final 1.1 archive repeated that contract successfully
in the same snapshot-protected environment (6 checks).
Never execute destructive lifecycle tests against production state
or an actual UPS; restore the pre-test snapshot before restarting NUT.
The package does not purge or reset events merely because it has been
upgraded or removed.
Final 1.0 and 1.1 package acceptance is documented in TESTING.md.

## Man pages

Use `man -L C 8 nut-group-controller` for English and
`man -L de_DE.UTF-8 8 nut-group-controller` for German (if that locale
is installed). `man 8 nut-group-controller` selects the local language.
