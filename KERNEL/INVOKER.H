/* INVOKER.H - the Xeno package manager.
 *
 * Invoker pulls package archives from a repository over HTTP, verifies
 * them with SHA-256, unpacks them onto the FAT32 root and remembers what
 * it installed so a package can be removed again.  It lives in the kernel
 * because the packages themselves run in ring 3 and have no syscall for
 * sockets: the shell drives it through invoker_run().
 *
 * Repository layout (served by nginx, built by TOOLS/XPKG.PY):
 *
 *   GET /index.txt        one line per package, fields split by spaces:
 *                         name version size sha256 file description...
 *                         '#' starts a comment line
 *   GET /pkgs/<name>.zip  the archive; entries carry their target paths
 *                         ("SYSX/BIN/XEDIT.ELF"), so installing is just
 *                         unpacking onto the root of the volume
 *
 * Installed state lives in /SYSX/PKGS/<NAME>.LST: a '# invoker <name>
 * <version>' header followed by every path the package wrote.
 *
 * The repository URL defaults to the LAN address and can be overridden
 * with the `repo` key of /SYSX/SETTINGS.INI, so the same image works on
 * the bench and once the box is on the public internet.
 */
#pragma once
#include "TYPES.H"

#define INVOKER_MAX_PKGS 32

/* repository URL in use ("http://host:port[/base]") */
const char *invoker_repo(void);

/* fetch index.txt and print the packages, one screen at a time */
void invoker_list(void);

/* install / remove one package by name; returns 0 on success */
int invoker_install(const char *name);
int invoker_remove(const char *name);

/* reinstall every package whose index version differs from the installed
 * one; returns the number of packages updated, -1 on a repository error */
int invoker_update_all(void);

/* shell entry point: parses the command line and runs the operation */
void invoker_run(const char *args);

/* `zip <archive>` - list the entries of an archive
 * `unzip <archive> [destdir]` - unpack it onto the volume; an encrypted
 * member makes it ask for the password on the console                 */
void zipcmd_list(const char *archive);
void zipcmd_extract(const char *archive, const char *destdir);
