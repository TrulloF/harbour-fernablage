#!/bin/sh
# File Browser (ichthyosaurus, 3.10.0) does two things on its UI thread that,
# on a network mount, wait for the server, so the app freezes and Sailfish
# offers "wait or close":
# - it counts the entries of every visible folder (one server request each);
#   below ~/Remote the count is shown as "–" instead;
# - it reads the view settings of the opened folder from <folder>/.directory.
#   Checking whether that file exists waits until rclone has listed the whole
#   folder (seconds on a Fritz!Box FTP, more with a sleeping USB drive), once
#   for every page. Below ~/Remote the pages use the global view settings only.
#   (The Fritz!Box FTP hides dotfiles anyway, so .directory never worked there.)
# - with previews on, it reads the start of every visible file to find its type
#   (a download per file over FTP), and the thumbnailer downloads every image;
#   below ~/Remote the list shows file-type icons instead (gallery mode stays).
# - each list icon asks for its file's type even with previews off (FileIcon
#   compares a url with "", which is never equal), and that type is found by
#   reading the start of the file: for every entry of every page, including the
#   parent folders File Browser opens behind the chosen one, seconds per file
#   over FTP. The icon now asks only when it shows a thumbnail.
# Everything else stays as it is.
#
# Run as root on the phone:   sh patch-file-browser.sh [--undo]
# An update of File Browser overwrites the patch: run it again then.
exec python3 - "$@" <<'EOF'
import os, shutil, sys

QML = os.environ.get("QMLDIR", "/usr/share/harbour-file-browser/qml")
REMOTE = r'/^\/home\/[^\/]+\/Remote(\/|$)/'
EDITS = {
    "components/DirectoryPageEntry.qml": [(
        'text: isLink ? (size+" "+Paths.unicodeArrow()+" "+symLinkTarget) : (size)',
        'text: isDir && ' + REMOTE + '.test(dir) ? "–" : isLink ? (size+" "+Paths.unicodeArrow()+" "+symLinkTarget) : (size)')],
    "pages/DirectoryPage.qml": [(
        "    DirectorySettings {\n        id: prefs\n        path: dir\n",
        "    DirectorySettings {\n        id: prefs\n        path: " + REMOTE + '.test(dir) ? "" : dir\n'), (
        "    property bool _thumbnailsEnabled: viewState !== '' && viewState !== 'gallery'\n",
        "    property bool _thumbnailsEnabled: viewState !== '' && viewState !== 'gallery' && !" + REMOTE + ".test(dir)\n")],
    "pages/ViewSettingsPage.qml": [(
        "    DirectorySettings {\n        id: prefs\n        path: dir\n",
        "    DirectorySettings {\n        id: prefs\n        path: " + REMOTE + '.test(dir) ? "" : dir\n')],
    "components/FileIcon.qml": [(
        '        mimeType: source !== "" ? mimeTypeCallback() : ""\n',
        '        mimeType: _doShowThumbnail && file !== "" ? mimeTypeCallback() : ""\n')],
    "components/DirectoryPopup.qml": [(
        "    DirectorySettings {\n        id: prefs\n        path: directory\n",
        "    DirectorySettings {\n        id: prefs\n        path: " + REMOTE + '.test(directory) ? "" : directory\n')],
}

def undo():
    for rel in EDITS:
        f = os.path.join(QML, rel); bak = f + ".fernablage-orig"
        text = open(f).read()
        if os.path.exists(bak) and any(repl in text for old, repl in EDITS[rel]):
            shutil.copyfile(bak, f); os.remove(bak); print("restored:", rel)
        else:
            print("not patched:", rel)

def install():
    new = {}
    for rel, edits in EDITS.items():
        f = os.path.join(QML, rel)
        text = current = open(f).read()
        for old, repl in edits:
            if repl in text:
                continue  # this edit is in already (patched by an earlier version)
            if text.count(old) != 1:
                sys.exit("File Browser has changed (%s), nothing patched" % rel)
            text = text.replace(old, repl)
        if text == current:
            print("already patched:", rel); continue
        new[f] = (text, rel)
    for f, (text, rel) in new.items():
        bak = f + ".fernablage-orig"
        if not os.path.exists(bak):
            shutil.copy2(f, bak)
        tmp = f + ".fernablage-new"
        with open(tmp, "w") as out:
            out.write(text)
        shutil.copymode(f, tmp); os.replace(tmp, f)
        print("patched:", rel)
    if new:
        print("close and reopen File Browser")

undo() if sys.argv[1:] == ["--undo"] else install()
EOF
