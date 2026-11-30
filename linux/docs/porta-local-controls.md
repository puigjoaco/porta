# Own-user host controls

The Porta host exposes `$XDG_RUNTIME_DIR/porta-host.sock` while its GameStream
server is running. This is a Linux `AF_UNIX/SOCK_STREAM` endpoint, owned by the
host uid with mode `0600`. The runtime directory must be owned by that uid with
mode `0700`. There is no TCP fallback.

Every accepted connection is checked with `SO_PEERCRED`; only the host uid is
allowed. `porta-hostctl` also checks the socket, directory and server uid. Each
connection carries one UTF-8 JSON object followed by a newline, and receives one
JSON object followed by a newline. Requests are limited to 4096 bytes and responses
to 65,536 bytes including the newline. Larger responses return `response_too_large`.
Untrusted pairing device names are truncated to a complete UTF-8 prefix of at most
128 bytes at registry intake; all 32 pending requests fit the response budget even
with maximum JSON escaping. Incomplete
reads and blocked writes to two seconds, and workers to four. Unknown operations,
wrong types and malformed JSON fail closed. Input and exception details are never
logged or returned.

Requests use `action` plus these fields:

| Action | Fields | Result in addition to `schema_version: 1`, `ok` |
| --- | --- | --- |
| `state` | — | `pairings`, `clients` |
| `pairing.list` | — | `pairings`: `id`, `name`, `address` |
| `pairing.approve` | `id`, `pin`, `name` | Final cryptographic handshake outcome |
| `pairing.reject` | `id` | Cancellation outcome |
| `clients.list` | — | `clients`: `uuid`, `name`, `enabled` |
| `clients.remove` | `id` (client UUID) | Unpair outcome; disconnects that client's sessions |
| `session.end` | — | Terminates incoming streaming sessions |

The host uses the existing `nvhttp::get_pending_pairings`, `pin`,
`cancel_pairing`, `get_all_clients`, `unpair_client` and
`rtsp_stream::terminate_sessions[_by_cert]` implementations. It does not copy
pairing crypto or persistence. PIN approval validates the same four ASCII digits,
32-character hexadecimal pairing ID and 1–128-byte client name as the web API.
A server-wide budget allows five validly formed PIN submissions per minute;
reconnecting does not reset it. The current web PIN handler has field validation
and shared pairing-state validation but no separate PIN-submission budget. Its
administration routes, authentication and CSRF behavior are unchanged.

Removing a client revokes its pending launches and every RTSP socket retaining a
launch object, and stops its active streams. Stream startup revalidates the enabled
certificate while excluding authorization changes through insertion and startup.
HTTP launch and resume also revalidate the requesting connection's own certificate
under the local-control lock before display, encoder or application/prep changes;
an already authenticated connection cannot launch after native removal. The launch
identity comes from that connection, even if another client authenticated later.
Local removals and HTTP launch/resume/teardown transactions serialize last-client
cleanup; shared process-manager operations also serialize across all callers.

Outgoing clients can cancel an unfinished handshake with
`/pair?uniqueid=<client-id>&phrase=cancel&salt=<attempt-salt>`. The host only removes
the matching temporary attempt; it never removes a linked client. This allows an
immediate retry without waiting for expiration, and an old salt cannot cancel a
new attempt. Desktop cancellation cleanup has a 1.5-second deadline and remains
best effort if the host becomes unreachable.

`porta-hostctl` provides:

- `pairing list --json`
- `pairing approve <pairing-id> --json`, with the `pin` and `name` JSON object on stdin
- `pairing reject <pairing-id> --json`
- `clients list --json`
- `clients remove <client-uuid> --json`
- `session end --json`

The PIN never appears in process arguments. `status --json` adds `local_control`,
`pairings` and `linked_clients` without changing the existing streaming-client
fields. These operations never invoke polkit. `enable` and `disable` retain the
existing polkit authorization path for changing the system service.

The listener uses a checked regular `0600` lock file and a nonblocking exclusive
lock to prevent two hosts from claiming the endpoint. It removes only an own-uid
socket for which a connection probe reports `ECONNREFUSED`; regular files,
symlinks, foreign-owned sockets and live listeners are preserved. On normal
shutdown, the socket is unlinked only if its inode still matches this listener.
The non-secret lock file remains in the runtime directory. A crash can leave a
stale socket, recovered on the next start. During shutdown, existing pairing
requests expire to release PIN waiters before worker threads are joined.

This is at least as safe as the existing loopback administration channel for
these operations: authorization is tied to the kernel-reported owner of the
host, rather than to reusable web credentials. Other local users, network peers
and browser origins cannot connect to an own-user private Unix socket. No web
credential or CSRF token is exported to the desktop. The owning uid already owns
the host configuration and can signal its process; this endpoint grants only
that uid a small subset of administration actions. It does not grant service,
root, arbitrary-file, command-execution or general configuration privileges.
