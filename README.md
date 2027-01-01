# Fernablage

Mounts network and cloud storage as ordinary folders on Sailfish OS (`harbour-fernablage`), so every app can use them: SFTP, SMB, WebDAV/Nextcloud, FTP/FTPS, OneDrive, Google Drive and Dropbox. It is a front end for [rclone](https://rclone.org).

- Mounts appear under `~/Remote/<name>` and stay mounted when the app is closed (a user service runs `rclone rcd`).
- Optional mounting at login, after the device has been unlocked.
- Unmounting waits for files that are not uploaded yet.
- Passwords and tokens are protected with rclone's config encryption; the key is kept only in Sailfish Secrets.
- SFTP server keys are checked at every connection.
- Cloud logins (OneDrive, Google Drive, Dropbox) open in the browser.

The app downloads rclone itself (Settings, from downloads.rclone.org, checked against its SHA-256 sum) into `~/.local/share/io.github.trullof/harbour-fernablage/`. The user interface is in German and English (English for every system language other than German). The app runs unsandboxed, because FUSE mounts and the user service need it.

## Videos in Gallery and Flimmer

Sandboxed apps only see the usual folders (Videos, Downloads, ...), not `~/Remote`. For Gallery and [Flimmer](https://github.com/TrulloF/harbour-flimmer) the package installs a sandbox rule in `/etc/sailjail/permissions/` that allows it. It applies from the next start of the player. Other sandboxed apps still cannot open files there.

## Folder in use

A folder cannot be unmounted while a program uses it. Fernablage then shows a page that names the programs and offers "End and unmount": it asks them to quit, forces them after 3 seconds, and unmounts after the usual check for unfinished uploads. Only the programs on that page are ended, never system services such as the home screen.

## File Browser freezes on network folders

If [File Browser](https://openrepos.net/content/ichthyo/file-browser) (3.10.0) hangs on a mounted folder, or Sailfish offers "wait or close", the cause is in File Browser, not in Fernablage or rclone. File Browser does slow file work on its user interface thread, which is harmless on the phone's own storage but takes seconds per file on a network server:

- It reads the start of every file in a list to find its type, even when previews are switched off and the type is never used. A comparison in `FileIcon.qml` (`source !== ""` on a url property) is always true. It does this for every folder it opens, including the parent folders it opens behind a deep path. In one folder with large backup files on a Fritz!Box this took over 30 seconds.
- It counts the entries of every subfolder shown, one server request each.
- It looks for a `.directory` file with view settings in each folder it opens, which waits until the server has listed the whole folder.

Other apps that use the mounts are not affected. `tools/patch-file-browser.sh` (optional, run as root on the phone, `--undo` removes it) works around all three:

- File types are looked up only when a preview is shown.
- Below `~/Remote`, File Browser shows "–" instead of folder sizes, no previews, and only its global view settings.

It keeps backups of the files it changes. An update of File Browser overwrites the patch, so run it again after one.

## When a server stops answering

rclone waits up to 5 minutes for a server that has stopped answering, and every app that looks into the folder freezes with it. For FTP, SFTP and SMB, Fernablage limits this to about one minute (WebDAV and cloud services keep rclone's limit, because they can need minutes to finish a large upload). Meanwhile the connection shows that the server is not answering, and "Unmount now" releases the waiting apps at once: they get an error, and files that are not uploaded yet stay in the cache until the next mount.

## Build

Sailfish SDK, target `SailfishOS-5.2.0.23-aarch64`:

```
sfdk build
```

Needs `fuse` and `openssh-clients` on the phone (pulled in by the package).

## License

MIT (see `COPYING`). rclone is MIT licensed and is not bundled. Not affiliated with rclone, Microsoft, Google or Dropbox.
