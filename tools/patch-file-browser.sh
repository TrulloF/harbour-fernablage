#!/bin/sh
# File Browser counts the entries of every visible folder on its UI thread.
# On a network mount each count is a request to the server (seconds over the
# internet), so the app freezes. This shows "–" instead of the count for
# folders below ~/Remote; everything else stays as it is.
#
# Run as root on the phone:   sh patch-file-browser.sh [--undo]
# An update of File Browser overwrites the patch: run it again then.
set -e
F=${FILE:-/usr/share/harbour-file-browser/qml/components/DirectoryPageEntry.qml}
OLD='text: isLink ? (size+" "+Paths.unicodeArrow()+" "+symLinkTarget) : (size)'
NEW='text: isDir \&\& /^\\/home\\/[^\\/]+\\/Remote(\\/|$)/.test(dir) ? "–" : isLink ? (size+" "+Paths.unicodeArrow()+" "+symLinkTarget) : (size)'
BAK="$F.fernablage-orig"

if [ "$1" = "--undo" ]; then
    grep -q '/Remote(' "$F" || { echo "not patched"; exit 0; }
    cat "$BAK" > "$F"
    rm "$BAK"
    echo "original restored"
    exit 0
fi
if grep -q '/Remote(' "$F"; then echo "already patched"; exit 0; fi
[ "$(grep -cF "$OLD" "$F")" = 1 ] || { echo "File Browser has changed, nothing patched"; exit 1; }
cp -p "$F" "$BAK"
# "|" also occurs in the new text, so "#" separates
sed "s#text: isLink ? (size+\" \"+Paths.unicodeArrow()+\" \"+symLinkTarget) : (size)#$NEW#" "$BAK" > "$F"
grep -q '/Remote(' "$F" || { cat "$BAK" > "$F"; echo "patching failed, original restored"; exit 1; }
echo "patched; close and reopen File Browser"
