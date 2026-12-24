# Fernablage

Mounts network and cloud storage as ordinary folders on Sailfish OS (`harbour-fernablage`), so every app can use them: SFTP, SMB, WebDAV/Nextcloud, FTP/FTPS, OneDrive, Google Drive and Dropbox. It is a front end for [rclone](https://rclone.org).

- Mounts appear under `~/Remote/<name>` and stay mounted when the app is closed (a user service runs `rclone rcd`).
- Optional mounting at login, after the device has been unlocked.
- Unmounting waits for files that are not uploaded yet.
- Passwords and tokens are protected with rclone's config encryption; the key is kept only in Sailfish Secrets.
- SFTP server keys are checked at every connection.
- Cloud logins (OneDrive, Google Drive, Dropbox) open in the browser.

The app downloads rclone itself (Settings, from downloads.rclone.org, checked against its SHA-256 sum) into `~/.local/share/io.github.trullof/harbour-fernablage/`. The user interface is in German and English (English for every system language other than German). The app runs unsandboxed, because FUSE mounts and the user service need it.

`tools/patch-file-browser.sh` (optional, as root) stops File Browser from counting the entries of every network subfolder, which makes slow servers freeze its folder list.

## Build

Sailfish SDK, target `SailfishOS-5.1.0.11-aarch64`:

```
sfdk build
```

Needs `fuse` and `openssh-clients` on the phone (pulled in by the package).

## License

MIT (see `COPYING`). rclone is MIT licensed and is not bundled. Not affiliated with rclone, Microsoft, Google or Dropbox.
