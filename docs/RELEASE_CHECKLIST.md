# Version 1.1 release checklist

Stage 48 completed the planned feature work. Stage 49 froze that
scope and passed the full development preflight. Stage 50 completed
RC1 acceptance. Stage 51 approved and published the final source and
exact original archive as 1.1 in the private development repository
on 29 December 2026. The public source snapshot excludes prior
Git history and release assets; it does not qualify a rebuilt archive.

## Evidence already recorded

- [x] Stage 48: 809 offline and 37 native CLI/transition/outage checks,
  all passed on ngc-test-vm (660ad1a).
- [x] Earlier development archive: 16 isolated packaged TLS/systemd
  checks passed, with no change to the installed package.
- [x] Earlier development archive: 13 actual 1.0.1 to 1.1~dev1
  upgrade/reinstall checks passed. Original configuration and rollback
  archive retained; installed controller inactive and disabled.

- [x] Stage 49: full ordinary-user preflight passed on ngc-test-vm
  (b93a657215604c1ac7570818a7626c8f803e24e9). Development archive
  `1.1~dev1`, amd64, SHA256
  `199716a707ab99352f4afcb0fe24509fb42b113bcd77017c72deefb43c3c48cf`.

- [x] Stage 50: RC1 (48a90f951852d50bc4a91efd760dc547d89b6b46),
  Debian 1.1~rc1 amd64 SHA256
  `54714024d9cff66d624396884ef345d0f285992431fbfbb5234204d09e5044d6`.
  954 ordinary-user preflight check executions, 16 packaged TLS/systemd,
  13 upgrade/reinstall, downgrade to 1.0.1 and 5 lifecycle checks passed.
  ZFS pre-test snapshot restored and the RC1 installation verified.

- [x] Stage 51: final 1.1 (b98152a2fa73aedf40c82231c91133ed74b2a879),
  amd64 SHA-256
  `eb21bd68a9666fea5d2a754fdd3d9fa31ae5b038ef26375b3879adab70648c30`.
  956 preflight check executions (31 repeated source checks included),
  16 packaged TLS/systemd, 13 installed upgrade/reinstall and 6 final
  lifecycle checks: 991 total, zero failures.
  The final snapshot was restored, installed versions, inactive/disabled
  services, empty domains and retained archive digest verified.
  In the original repository, main was fast-forwarded to the accepted
  source, tag v1.1 created, and the maintainer published the private
  release with package and checksum.

These results do not qualify a subsequently built archive. The stage
49 archive was not installed; it must not be used as a substitute for
the retained archive of the earlier installed development package.

## Stage 49 — ordinary-user preflight (passed)

On Debian ngc-test-vm, as the ordinary development user, from a clean
`develop` checkout with the native NSS dependencies described in
[PACKAGING.md](PACKAGING.md):

    git pull --ff-only origin develop
    make test-release

- [x] Clean build and every offline regression suite.
- [x] Native NUT query, publication, runtime, explicit TEST/LIVE/OFF CLI,
  TLS contract, transition and outage suites. Only isolated fixtures
  are used; no actual UPS or site configuration is required.
- [x] Build and inspect the Debian archive. Record source commit,
  executable version, package version, architecture and SHA256.

Run sequentially, not alongside other builds or edits. The target
rejects root and dirty source trees; it does not install a package,
start or enable an installed service, or require privileged tests.
The development archive could be rebuilt; retain copies of previously
accepted archives separately. Do not rebuild over an accepted RC1 archive.

## Stage 50 — release candidate (passed)

- [x] Review the preflight result before changing
  the version. The candidate labels are executable
  `1.1-rc1` and Debian `1.1~rc1`.
- [x] Repeat the full preflight with candidate-specific version checks.
  Record and retain the exact candidate archive, digest and source
  commit. Do not silently replace an accepted archive of the same version.
- [x] Run the reviewed packaged TLS/systemd isolation fixture against
  that archive. Use a root-owned private copy of the exact archive,
  verified digest and reviewed fixture scripts. No installed service
  activation or production endpoint.
- [x] Apply reviewed candidate upgrade/reinstall acceptance on ngc-test-vm
  only after checking installed version, service configuration and
  TEST/LIVE directories. Verify both controller and monitor remain
  inactive and disabled, local configuration is retained (or only an
  unmodified shipped default is updated), monitor is unchanged, and
  no initialisation or LIVE activation occurs. Preserve the previous
  archive and configuration outside the package directories.
- [x] Separately qualify stable 1.0.1 to candidate upgrade and package
  removal, purge and downgrade. The maintainer authorised ngc-test-vm
  as a disposable, snapshot-protected test environment. All NUT
  services were stopped. Synthetic TEST/LIVE marker data retained
  bytes, ownership, permissions and inodes; purge removed the conffile
  and fresh install restored the shipped default. Restored the ZFS
  snapshot before starting the VM again. Never use a production host.

At the end of stage 50 ngc-test-vm had the accepted RC1 installed,
inactive and disabled. Stage 51 then upgraded RC1 to 1.1 and used a
new snapshot for the final isolated lifecycle test.

## Stage 51 — stable release (passed and published)

- [x] Prepare the final version after successful RC1 acceptance:
  executable and archive `1.1`, version-specific tests and release notes.
- [x] Run the full preflight and repeat exact-final-archive acceptance
  (package/systemd, RC1 upgrade/reinstall and snapshot-protected
  lifecycle with `tests/test_release_lifecycle.sh`). Before the lifecycle
  test take a new snapshot of the accepted final installation, stop all
  NUT services, and restore the snapshot after testing.
  Retain the archive, digest, source commit and verified results.
- [x] Only after explicit maintainer approval, merge the accepted
  source to main, create the release tag on that accepted commit
  and publish the exact verified archive and SHA256. A rebuilt
  archive requires its own acceptance.

This checklist records historical acceptance of the original archive.
The public source snapshot and its documentation are not a rebuilt or
qualified release archive.

A software release does not authorise production installation.
Real-site migration and LIVE activation require independent review
of the NUT configuration, trust, existing durable state, UPS and
emergency shutdown behaviour. See [LIVE.md](LIVE.md) and
[TLS.md](TLS.md).
