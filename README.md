# NUT Group Controller

Centralised, time- and battery-dependent shutdown group controller for
Network UPS Tools (NUT).

The controller determines a shutdown group on the central NUT server.
NUT Group Monitor clients
can interpret that group and execute their local action sequences.

## Status

**Public source snapshot of version 1.1.** This is the starting point
for open development and discussion with the NUT community. Earlier
private development history and release assets are not included.

The controller runtime source, packaging scripts and systemd units are
unchanged from the accepted 1.1 release. Documentation was updated for
public review, and machine-specific test identifiers were anonymised;
privileged test fixtures retain a dedicated hostname guard.
The original 1.1 amd64 archive passed 991 check executions (31 repeated
package source checks included), with zero failures, on Debian 13
with NUT 2.8.1 NSS. A newly built public-source archive is a different
artifact and requires its own acceptance. The historical results are
described in [testing](docs/TESTING.md) and
[release notes](docs/RELEASE_NOTES.md).

Version 1.1 adds verified NUT STARTTLS and read-only controller status
(including voltage, event age and remaining thresholds) while
preserving TEST/LIVE separation and durable event recovery. Version
1.0 introduced explicit TEST and LIVE modes, monotonic time/charge
escalation, durable event recovery and confirmed reset. Version 1.0.1
added opt-in OFF-token compatibility.

The installed package defaults to TEST and never starts or enables
the controller automatically. The documented interface is compatible
with NUT Group Monitor 1.1.1, a separate companion project not included
in this repository. Production deployment and LIVE migration require
independent review; release acceptance does not imply activation on
the actual UPS server.

## Build and test the core modules

A C17 compiler, make and Python 3 are sufficient for the offline tests
on Linux (run as an ordinary user):

```sh
make test
```

This only builds and runs offline tests (including temporary file fixtures). It does not
contact NUT, publish production groups or execute system actions. See
[testing](docs/TESTING.md) and [configuration](docs/CONFIGURATION.md).
For the native NUT integration test, install the libupsclient development
package (Debian: `libupsclient-dev`), pkg-config and Python 3, then run:

```sh
make test-nut-native
make test-runtime-native
make test-cli-native
```

These tests start temporary loopback NUT fixtures on ephemeral ports.
They never connect to a real UPS. The runtime test also uses private TEST
state and publication files. The native target uses the real library;
the offline test target uses a test double only.

For the real dummy-ups publication fixture (requires installed `dummy-ups`,
`upsd`, `upsc` and Python 3), run as an ordinary user:

```sh
make test-publish-native
```

This runs a separate temporary NUT server and driver on loopback. It does
not change the system's NUT configuration or service.

To build the actual foreground program (also requires `libupsclient-dev`
and pkg-config):

```sh
make program
./build/nut-group-controller --help
./build/nut-group-controller --version
```

`--check-config` reads a trusted configuration without network access;
TLS preflight requires the service identity and qualified backend.
`--check-idle-state` checks a stopped controller's existing durable event
record under its exclusive lock without modifying it. See
[transport migration](docs/CONFIGURATION.md#transport-migration-plain--tls).
`--run-test` requires explicit private state and TEST publication paths,
a non-root identity and MODE=TEST. See
[configuration](docs/CONFIGURATION.md#command-line-and-test-paths) for
the path requirements. The explicit `--run-live` command requires MODE=LIVE,
matching sibling `live/state` and `live/publish` directories, and an existing
`control.dev` definition. Do not connect it to deployed control devices until
a reviewed site migration. See [LIVE](docs/LIVE.md).

For isolated foreground status testing, provision a separate private
0700 directory owned by the controller with leaf
`nut-group-controller-test` or `nut-group-controller-live`. Add
`--status-dir ABSOLUTE_PATH` to an otherwise valid foreground
invocation; in another terminal use:

```sh
watch -n 2 ./build/nut-group-controller --status --config ABSOLUTE_CONFIG --status-dir ABSOLUTE_PATH
```

The status reader shows the original fresh NUT status tokens separately
from interpreted UPS power; stale or failed samples are unavailable.
If the UPS exposes `battery.voltage`, the status also shows its reported
voltage in volts and independent observation age. The running controller
reads this optional value in a separate idle-window query, not through
the status command. Attempts are at least 30 seconds apart (or one
poll interval, if longer); expired, failed or unavailable values are
not shown as zero. During an active event, the first accepted battery
observation (UTC) and monotonic elapsed event age are separate from
observed battery time. A restored active event has no inferred start
or elapsed age. All configured groups above the desired group are
listed with time and/or charge thresholds. A fresh, reconciled battery
observation can show a conditional UTC estimate for the next time
criterion; a charge rule may trigger earlier. The status reader never
queries NUT or modifies event data. It refuses
missing, stale, mismatched or unverifiable data. The shipped service
unit provisions the private, mode-specific directory under `/run`.
Once the service has been explicitly configured
and started, an administrator can use:

```sh
watch -n 2 nut-group-controller --status
```

The status directory and snapshot are removed on stop by systemd.

See [service setup and acceptance](docs/SYSTEMD.md) for the TEST-default
systemd unit and explicit LIVE override. Neither the build nor the ordinary tests install, enable
or start a system service.

For the 1.1 Debian package (TEST by default), run on Debian:

```sh
make test-package
```

For the complete ordinary-user release preflight from a clean Git
checkout on a dedicated test host, run `make test-release`. It performs a clean build,
all offline and native test suites sequentially, verifies the archive
and prints its SHA256 with the source commit. It never installs or
activates a service. See the [release checklist](docs/RELEASE_CHECKLIST.md)
for the separately reviewed root and disposable-VM checks.

See [packaging](docs/PACKAGING.md) for build dependencies, the explicit
TEST bootstrap and the preservation of existing state. English and
German section-8 manual pages are included. Building a package does not
install it or start a service.

The shipped [example](conf/nut-group-controller.conf.example) is a TEST
fixture, not an accepted production policy.

## Design

- Central time and battery-charge thresholds with OR semantics.
- Monotonic escalation during a power event.
- Delayed, confirmed return to idle.
- Compatibility with the existing monitor's `shutdown.group` interface.
- Separate TEST and LIVE behaviour, with no autonomous host shutdown
  or UPS output switching by the controller.
- Existing NUT critical shutdown and FSD semantics remain independent.

See [requirements](docs/REQUIREMENTS.md) and
[architecture](docs/ARCHITECTURE.md).
See the [roadmap](docs/ROADMAP.md) for planned releases.

The design is related to [NUT feature request #3574](https://github.com/networkupstools/nut/issues/3574).
The project is not affiliated with or incorporated into upstream NUT.
Upstream integration is a design goal: reuse NUT's existing APIs and
infrastructure, avoid parallel implementations, and keep the reusable
group evaluator separate from standalone deployment adapters. See the
[architecture](docs/ARCHITECTURE.md#upstream-integration-principles-agreed-28-december-2026).

Development takes place on `develop`. The `main` branch is reserved
for reviewed, accepted milestones.

## Licence and development

Project initiated and maintained by Robert Riedel (CALX / RobCalx).
Developed with AI-assisted programming using OpenAI ChatGPT under the
maintainer's technical direction, review and validation.

The project's original material is licensed under the GNU General Public
License, version 2 or (at your option) any later version (GPL-2.0-or-later),
to the extent that applicable rights exist. This does not claim copyright
in material that is not copyrightable or change third-party terms.

See [LICENSE](LICENSE) and [CONTRIBUTING.md](CONTRIBUTING.md).
