# Contributing

This project is maintained by Robert Riedel (CALX / RobCalx). Development
uses AI-assisted programming under the maintainer's technical direction,
review and validation.

## Licence and provenance

The project's original material is made available under GPL-2.0-or-later
to the extent of applicable rights. See [LICENSE](LICENSE). Existing
third-party copyright and licence notices must be retained. Do not copy
code from another project without checking its licence and provenance.
Record the origin and licence of non-original material.

Disclose substantial AI assistance when submitting changes, review the
output and test it. Do not represent generated code as entirely handwritten.
A Git sign-off is not a cryptographic signature; sign off under the
[Developer Certificate of Origin](https://developercertificate.org/) only
when you can truthfully make the certification. Never sign on another
person's behalf.

## Development

Use the `develop` branch for work, keep changes focused and include
appropriate tests. Do not change production UPS or shutdown policies
when running development tests. Do not commit credentials, private keys,
or operational configuration containing sensitive information.


## Public history and privileged fixtures

The public history begins with the version 1.1 source snapshot.
Previous private source history and accepted binary archives are not
included. Runtime source and package/service implementation are
unchanged; documentation and test-host identifiers were sanitised.
The privileged lifecycle fixtures intentionally require a dedicated
snapshot-protected disposable test VM named `ngc-test-vm` and are
not general-purpose installation procedures. Ordinary tests do not
require that hostname or root.
