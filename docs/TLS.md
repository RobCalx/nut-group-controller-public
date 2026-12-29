# TLS transport — administrator guide

The controller supports NUT_TRANSPORT=TLS_REQUIRED with the native NUT
libupsclient STARTTLS API and peer certificate verification. PLAIN remains
the default. This guide describes provisioning the client trust database
and renewing certificates. It complements the configuration reference in
[CONFIGURATION.md](CONFIGURATION.md).

## Supported configuration

- Reviewed backend: Debian NUT 2.8.1 with the NSS libupsclient backend.
  Other backends or NUT versions require a separate reviewed acceptance.
- NUT_SERVER must be a DNS peer name (for example a DNS name of the NUT
  server); IP literals are refused until a qualified identity contract
  exists.
- CERTPATH is a canonical absolute filesystem directory path, not an NSS
  sql: URI. The controller constructs the internal sql: URI itself.

## Provision the client trust database

The trust database is an administrator-managed, read-only NSS SQL
database. The controller validates only its filesystem contract and does
not create, repair or write it.

1. Create the database directory with a trusted ancestry (root or the
   service identity owned, not group/other writable, no symbolic links).
2. Initialise a fresh, empty NSS SQL database with certutil (libnss3-tools):

   ```sh
   certutil -d sql:/path/to/client-db -N --empty-password
   ```

3. Independently verify the CA certificate through the site PKI, then import
   it (never copy the server private key into the client database):

   ```sh
   certutil -d sql:/path/to/client-db -A -n "site-ca" -t "CT,," -a -i ca.pem
   ```

4. The directory must contain exactly cert9.db, key4.db and pkcs11.txt.
   Extra entries such as journals or WAL files, symbolic links and special
   files are refused. Set the files readable but not writable by the
   service identity and the directory readable and searchable but not
   writable. For an installed service, use root:ngc ownership, files
   0640 and directory 0750, under a path readable by the systemd unit
   (ProtectHome=yes). For an isolated fixture owned by the development
   user, files 0400 and directory 0500 are suitable.
5. Configure the controller:

   ```text
   NUT_TRANSPORT=TLS_REQUIRED
   CERTPATH=/path/to/client-db
   NUT_SERVER=dns-name-of-the-nut-server
   ```

   Verify as the service identity (installed service, from a root shell:
   `runuser -u ngc -- /usr/sbin/nut-group-controller --check-config`). This checks backend
   eligibility and filesystem metadata only; it does not verify the
   CA database contents or the server. With the controller running,
   use `--status` (also available to root on the installed service) to
   confirm fresh observed TLS with a verified peer.

## Renew certificates

Certificate renewal is an explicit administrator operation:

1. Stop the controller and wait for a clean shutdown.
2. Replace or renew the CA or server certificates as required by your
   PKI. Import updated CA certificates into the client trust database
   with certutil; the controller never modifies the database.
3. Restore the exact three-file SQL layout and the read-only ownership
   and modes after any certificate utility operation.
4. Start the controller again and verify with `--status` that the
   observed transport is TLS with a verified peer.

Changing CERTPATH or the configured peer name changes the persistent
event identity; use the reviewed transport migration procedure in
[CONFIGURATION.md](CONFIGURATION.md#transport-migration-plain--tls)
instead of copying or converting records.
