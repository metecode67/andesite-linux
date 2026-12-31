/* The conversation between andesite-sessiond (root) and the greeter or the
 * first-start assistant (user "greeter").
 *
 * One SOCK_SEQPACKET connection to SESSIOND_SOCKET. A request is a list of
 * strings, each ended by a NUL byte; the first is the command. So is the reply;
 * its first string is "ok" or "error", the second an error text for people.
 *
 *   users                         -> ok, then for each user: name, full name, uid, picture, "password" or "none"
 *   login NAME PASSWORD SESSION   -> ok; the session starts when the client has exited
 *   setup-done NAME PASSWORD SCHEME ACCENT STYLE READER -> as login, after ending the first-start mode
 *   status                        -> ok, message about the last session (may be empty), last user, last session
 *   poweroff | reboot | suspend   -> ok
 */
#pragma once
#define SESSIOND_SOCKET "/run/andesite/sessiond"
#define SESSIOND_MAX 65536
